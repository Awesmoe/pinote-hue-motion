# hue_motion

Turns a Raspberry Pi display on/off based on a Philips Hue motion sensor. When motion is detected the display powers on; after 120 seconds of no motion it powers off.

## Features

- Listens to the Hue Bridge SSE event stream (CLIP v2 API)
- Configurable active-hours windows — motion outside those windows is ignored
- Auto-reconnects if the event stream drops

## Prerequisites

- Raspberry Pi with `vcgencmd` available
- libcurl (`libcurl4-openssl-dev`)
- cJSON (`libcjson-dev`)
- A Philips Hue Bridge with an API key and a motion sensor

## Display driver

For `vcgencmd display_power` to work, the display driver in `/boot/firmware/config.txt` likely needs to be switched from `kms` to `fkms`:

```
dtoverlay=vc4-fkms-v3d
```

The full KMS driver (`vc4-kms-v3d`) does not support `vcgencmd display_power`.

## Configuration

Edit the `#define` values at the top of `hue_motion.c`:

| Define | Description |
|---|---|
| `BRIDGE_IP` | IP address of your Hue Bridge |
| `API_KEY` | Hue API key (application key) |
| `SENSOR_ID` | UUID of the motion sensor resource |
| `TIMEOUT_SECS` | Seconds of inactivity before the display turns off |

### Active hours (optional)

Create a `config.json` alongside the binary to restrict when motion detection is active:

```json
{
  "active_hours": [
    { "from": "07:00", "to": "23:00" }
  ]
}
```

Up to 3 windows can be defined. If no config file is present, motion detection is always active.

## Build

```sh
gcc -o hue_motion hue_motion.c -lcurl -lcjson -lpthread
```

## Run as a service

Copy and edit `hue_motion.service`, then:

```sh
sudo cp hue_motion.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now hue_motion
```

Note: the included service file references a Python script — update the `ExecStart` path to point to the compiled binary instead.
