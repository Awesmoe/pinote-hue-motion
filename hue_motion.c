#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <curl/curl.h>
#include <cjson/cJSON.h>

#define BRIDGE_IP       "192.168.0.67"
#define API_KEY         "changeme"
#define SENSOR_ID       "12341234-1234-abcd-abcd-12341234abcd"
#define TIMEOUT_SECS    120
#define DISPLAY_URL     "http://localhost:5000/display"   /* PiNote server */
#define CONFIG_FILE     "config.json"
#define MAX_WINDOWS     3

/* ── active hours ────────────────────────────────────────────────────────── 
 * Each window is stored as minutes since midnight, e.g. 07:30 → 450.
 */

typedef struct {
    int from;
    int to;
} TimeWindow;

static TimeWindow windows[MAX_WINDOWS];
static int        window_count = 0;

static int parse_hhmm(const char *s) {
    /* expects "HH:MM", returns minutes since midnight, or -1 on error */
    if (!s || strlen(s) < 5) return -1;
    int h = atoi(s);
    int m = atoi(s + 3);
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

static void load_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("No config file found at %s — motion always active\n", path);
        return;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 0) { fclose(f); printf("Config ftell error\n"); return; }
    rewind(f);

    char *data = malloc(size + 1);
    if (!data) { fclose(f); printf("Config malloc failed\n"); return; }
    size_t nread = fread(data, 1, size, f);
    data[nread] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(data);
    free(data);
    if (!root) { printf("Config parse error\n"); return; }

    cJSON *arr = cJSON_GetObjectItem(root, "active_hours");
    if (!arr || !cJSON_IsArray(arr)) {
        printf("No active_hours in config — motion always active\n");
        cJSON_Delete(root);
        return;
    }

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (window_count >= MAX_WINDOWS) break;
        cJSON *from_obj = cJSON_GetObjectItem(item, "from");
        cJSON *to_obj   = cJSON_GetObjectItem(item, "to");
        if (!from_obj || !to_obj) continue;
        int f_min = parse_hhmm(from_obj->valuestring);
        int t_min = parse_hhmm(to_obj->valuestring);
        if (f_min < 0 || t_min < 0) continue;
        windows[window_count].from = f_min;
        windows[window_count].to   = t_min;
        window_count++;
        printf("Active window: %s - %s\n",
               from_obj->valuestring, to_obj->valuestring);
    }

    cJSON_Delete(root);
}

static int is_active_now(void) {
    /* if no windows configured, always active */
    if (window_count == 0) return 1;

    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int minutes = lt.tm_hour * 60 + lt.tm_min;

    for (int i = 0; i < window_count; i++) {
        if (minutes >= windows[i].from && minutes <= windows[i].to)
            return 1;
    }
    return 0;
}

/* ── display state ───────────────────────────────────────────────────────── */

static int display_on = 0;

static void set_display(int on) {
    char cmd[160];
    snprintf(cmd, sizeof(cmd),
             "curl -sf -o /dev/null --max-time 5 -X POST " DISPLAY_URL "/%s",
             on ? "on" : "off");

    if (system(cmd) != 0) {
        /* keep the old state, so the next motion tries again */
        printf("Display %s failed, is PiNote running?\n", on ? "on" : "off");
        fflush(stdout);
        return;
    }

    display_on = on;
    printf("Display %s\n", on ? "on" : "off");
    fflush(stdout);
}

/* ── timer ───────────────────────────────────────────────────────────────── */

static pthread_t        timer_thread;
static pthread_mutex_t  timer_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t   timer_cond  = PTHREAD_COND_INITIALIZER;
static int              timer_reset = 0;
static int              timer_running = 0;

static void *timer_func(void *arg) {
    (void)arg;
    while (1) {
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += TIMEOUT_SECS;

        pthread_mutex_lock(&timer_mutex);
        timer_reset = 0;

        int rc = 0;
        while (!timer_reset && rc == 0)
            rc = pthread_cond_timedwait(&timer_cond, &timer_mutex, &deadline);

        int was_reset = timer_reset;

        if (was_reset) {
            pthread_mutex_unlock(&timer_mutex);
            printf("Timer reset\n");
            fflush(stdout);
            continue;
        }

        set_display(0);

        while (!timer_reset)
            pthread_cond_wait(&timer_cond, &timer_mutex);
        pthread_mutex_unlock(&timer_mutex);
    }
    return NULL;
}

static void motion_detected(void) {
    if (!is_active_now()) {
        printf("Motion ignored (outside active hours)\n");
        fflush(stdout);
        return;
    }

    pthread_mutex_lock(&timer_mutex);

    if (!display_on)
        set_display(1);

    if (!timer_running) {
        if (pthread_create(&timer_thread, NULL, timer_func, NULL) == 0)
            timer_running = 1;
        else
            fprintf(stderr, "Failed to create timer thread\n");
    }

    timer_reset = 1;
    pthread_cond_broadcast(&timer_cond);
    pthread_mutex_unlock(&timer_mutex);

    printf("Motion detected, timer reset\n");
    fflush(stdout);
}

/* ── SSE / curl ──────────────────────────────────────────────────────────── */

#define BUF_SIZE 65536

typedef struct {
    char   data[BUF_SIZE];
    size_t len;
} SseBuf;

static void process_line(const char *line, size_t len) {
    if (len < 5 || strncmp(line, "data:", 5) != 0)
        return;

    const char *json_str = line + 5;

    /* skip JSON parse if this event doesn't mention our sensor */
    if (!strstr(json_str, SENSOR_ID))
        return;

    cJSON *events = cJSON_Parse(json_str);
    if (!events) return;

    cJSON *event;
    cJSON_ArrayForEach(event, events) {
        cJSON *data_arr = cJSON_GetObjectItem(event, "data");
        if (!data_arr) continue;

        cJSON *item;
        cJSON_ArrayForEach(item, data_arr) {
            cJSON *id_obj = cJSON_GetObjectItem(item, "id");
            if (!id_obj || !cJSON_IsString(id_obj)) continue;
            if (strcmp(id_obj->valuestring, SENSOR_ID) != 0) continue;

            cJSON *motion_obj = cJSON_GetObjectItem(item, "motion");
            if (!motion_obj) continue;
            cJSON *motion_val = cJSON_GetObjectItem(motion_obj, "motion");
            if (!motion_val) continue;

            if (cJSON_IsTrue(motion_val))
                motion_detected();
        }
    }

    cJSON_Delete(events);
}

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    SseBuf *buf = userdata;
    size_t incoming = size * nmemb;

    if (buf->len + incoming >= BUF_SIZE) {
        fprintf(stderr, "Buffer overflow, clearing\n");
        buf->len = 0;
    }
    memcpy(buf->data + buf->len, ptr, incoming);
    buf->len += incoming;

    while (1) {
        char *newline = memchr(buf->data, '\n', buf->len);
        if (!newline) break;

        size_t line_len = newline - buf->data;
        if (line_len > 0 && buf->data[line_len - 1] == '\r')
            line_len--;

        process_line(buf->data, line_len);

        size_t consumed = newline - buf->data + 1;
        memmove(buf->data, buf->data + consumed, buf->len - consumed);
        buf->len -= consumed;
    }

    return incoming;
}

/* ── main ────────────────────────────────────────────────────────────────── */

int main(void) {
    load_config(CONFIG_FILE);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    char url[256];
    snprintf(url, sizeof(url), "https://%s/eventstream/clip/v2", BRIDGE_IP);

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Accept: text/event-stream");
    headers = curl_slist_append(headers, "hue-application-key: " API_KEY);

    SseBuf sse_buf = { .len = 0 };

    while (1) {
        printf("Connecting to Hue event stream...\n");
        fflush(stdout);

        CURL *curl = curl_easy_init();
        if (!curl) {
            fprintf(stderr, "curl_easy_init failed, retrying in 5s\n");
            sleep(5);
            continue;
        }

        curl_easy_setopt(curl, CURLOPT_URL,            url);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER,     headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION,  curl_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA,      &sse_buf);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE,  1L);

        CURLcode res = curl_easy_perform(curl);

        fprintf(stderr, "Stream ended: %s — reconnecting in 5s\n",
                curl_easy_strerror(res));
        curl_easy_cleanup(curl);
        sse_buf.len = 0;
        sleep(5);
    }
}
