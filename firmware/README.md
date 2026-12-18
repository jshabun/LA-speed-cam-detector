# Pace device firmware

The first build targets the DORHEA ESP32-S3 Super Mini, Adafruit Ultimate GPS #746,
MAX98357A amp, and one Adafruit RGB NeoPixel #1312. The sketch stores 125 Pace
zone polygons in flash. When the GPS course projects an entry within 1,000 feet
of a zone boundary, it plays a two-tone chime, says “Speed camera ahead,” and
then announces the posted speed limit.
The NeoPixel blinks red during the approach and while inside a zone. Outside
these conditions or without a current GPS fix, the pixel is off. The export
includes posted speeds. Camera mounting points, enforcement direction, and live
status are unavailable.

## Wiring

One USB-C cable powers the Mini and its peripherals. The Mini's `5V` header
pin supplies the GPS and amp, and its `3V3` pin supplies the NeoPixel.

```mermaid
flowchart LR
    USB["5 V USB power"] -->|"USB-C"| ESP["ESP32-S3 Super Mini"]
    ESP ---|"5V → VIN<br/>GND → GND<br/>GPIO1 ← TX<br/>GPIO2 → RX (optional)"| GPS["Adafruit Ultimate GPS #746"]
    ESP ---|"5V → VIN<br/>GND → GND<br/>GPIO5 → BCLK<br/>GPIO6 → LRC<br/>GPIO7 → DIN"| AMP["MAX98357A amp"]
    ESP ---|"3V3 → power pad<br/>GND → ground pad<br/>GPIO4 → 330 Ω resistor → IN"| PIX["Adafruit NeoPixel #1312"]
    AMP ---|"SPK+ → speaker +<br/>SPK− → speaker −"| SPK["4 Ω speaker"]
```

| ESP32-S3 Mini | Connect to |
| --- | --- |
| `GPIO1` | GPS `TX` |
| `GPIO2` | GPS `RX`, optional |
| `GPIO4` | 330 Ω resistor, then NeoPixel `IN` (`DIN`) |
| `GPIO5` | Amp `BCLK` |
| `GPIO6` | Amp `LRC` |
| `GPIO7` | Amp `DIN` |
| `3V3` | NeoPixel power pad on the input side |
| `GND` | GPS, amp, and NeoPixel GND |
| `5V` | GPS `VIN` and amp `VIN` |

With the Mini powered over USB-C, check for about 5 V between `5V` and `GND`
before connecting the modules. Use the Mini's `5V` pin as an output in this
setup. If the board resets or audio cuts out during the chime test, feed the amp's
`VIN` from the same USB supply upstream of the Mini and keep ground shared.

Connect the three NeoPixel wires on the input side. Put the resistor near the
pixel's data input and leave the `OUT` (`DOUT`) pad open. Adafruit documents
that this pixel can run at 3.3 V with reduced brightness. For 5 V pixel power,
run the GPIO4 signal through a 74AHCT125 or 74HCT245 powered at 5 V, then through
the resistor to the pixel. Share ground between the ESP32, shifter, and pixel.
[Adafruit #1312](https://www.adafruit.com/product/1312) ·
[NeoPixel wiring guide](https://learn.adafruit.com/adafruit-neopixel-uberguide/best-practices)

Connect the speaker across the amp's `SPK+` and `SPK−` terminals. Keep
`SPK−` off the ground rail. Leave the amp's `GAIN` and `SD` pins open.
For a GPS substitute, check the part's supply and serial signal voltages and
update `gpsBaud` as needed. This sketch expects standard NMEA RMC messages.

## Upload and bench test

Open `PaceDevice/PaceDevice.ino` in Arduino IDE with Espressif's ESP32 3.x board
package. Select **ESP32S3 Dev Module** and the ESP32 USB serial port. Enable
**USB CDC On Boot** and select **Hardware CDC and JTAG**, **DIO 80 MHz**,
**4 MB flash**, and the default **4 MB partition scheme**.

Open Serial Monitor at 115200 baud. Send `t` to preview the chime and spoken
alert and blink the LED red for five seconds. The bench test works without a GPS
fix. Send `s` for GPS, zone, audio, and LED test status, or `r` to check the
1,000-foot threshold against the N Figueroa St zone.
Try GPS outdoors with the antenna facing up. The sketch uses the Arduino ESP32
core's built-in RGB LED driver.

## Update the zones

The generated zone and speech headers are included with the sketch. Run the
following from the project root to regenerate them from a new Pace export,
then upload the sketch again. The speech generator uses the installed Microsoft
Zira Desktop voice in Windows PowerShell. Playback on the ESP32 is offline.

```powershell
node firmware/generate-zones.mjs C:/path/to/geo.json
powershell.exe -File firmware/generate-speech.ps1 -GeoJson C:/path/to/geo.json
```
