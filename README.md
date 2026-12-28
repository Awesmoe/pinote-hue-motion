# hue_motion

Turns a Raspberry Pi display on/off based on a Philips Hue motion sensor. When motion is detected the display powers on; after 120 seconds of no motion it powers off.

## Features

- Listens to the Hue Bridge SSE event stream (CLIP v2 API)
- Configurable active-hours windows — motion outside those windows is ignored
- Auto-reconnects if the event stream drops

## Prerequisites

- A running [PiNote](https://github.com/Awesmoe/pinote) server with the `/display` endpoints (`anidata` branch), and `curl`
- libcurl (`libcurl4-openssl-dev`)
- cJSON (`libcjson-dev`)
- A Philips Hue Bridge with an API key and a motion sensor

## How the display is switched

The daemon doesn't touch the display itself, it asks PiNote on the same Pi:

```
POST http://localhost:5000/display/on
POST http://localhost:5000/display/off
```

This works with the default KMS driver (`dtoverlay=vc4-kms-v3d` in `/boot/firmware/config.txt`). Earlier versions used `vcgencmd display_power`, which needed the old `vc4-fkms-v3d` driver. If you still have that line from back then, change it back to `vc4-kms-v3d` and reboot.

## Configuration

Edit the `#define` values at the top of `hue_motion.c`:

| Define | Description |
|---|---|
| `BRIDGE_IP` | IP address of your Hue Bridge |
| `API_KEY` | Hue API key (application key) |
| `SENSOR_ID` | UUID of the motion sensor resource |
| `TIMEOUT_SECS` | Seconds of inactivity before the display turns off |
| `DISPLAY_URL` | Address of PiNote's display endpoint |

### Active hours (optional)

Create a `config.json` in the working directory of the service to restrict when motion detection is active:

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
