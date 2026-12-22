# Waveshare ESP32-S3-Touch-AMOLED-1.75


[ESP32-S3-Touch-AMOLED-1.75](https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm) ESP32-S3-Touch-AMOLED-1.75 is a high performance, highly integrated microcontroller development board designed by Waveshare.\
In the smaller form, the 1.75-inch capacitive HD AMOLED screen, highly integrated power management chip, six-axis sensor (three-axis accelerometer and three-axis gyroscope), RTC, low-power audio codec chip and echo cancellation circuit are mounted on the board, which is convenient for development and embedding into the product.


## images

| [ESP32-S3-Touch-AMOLED-1.75](https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm)                                                                                                                                                                                           |
|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| <img style="width: 150px; height: auto; display: block; margin: 0 auto;" src= "https://www.waveshare.com/media/catalog/product/cache/1/image/800x800/9df78eab33525d08d6e5fb8d27136e95/e/s/esp32-s3-touch-amoled-1.75-1.jpg"> |
| <img style="width: 150px; height: auto; display: block; margin: 0 auto;" src= "https://www.waveshare.com/media/catalog/product/cache/1/image/560x560/9df78eab33525d08d6e5fb8d27136e95/e/s/esp32-s3-touch-amoled-1.75-b-3.jpg"> |
| <img style="width: 150px; height: auto; display: block; margin: 0 auto;" src= "https://www.waveshare.com/media/catalog/product/cache/1/image/560x560/9df78eab33525d08d6e5fb8d27136e95/e/s/esp32-s3-touch-amoled-1.75-b-1.jpg"> |


## Boo: fingerprint sensor (1.75C only)

Optional Hi-Link HLK-ZW0922 on UART1, 57600 8N1: sensor TX -> GPIO17, sensor RX <- GPIO39,
WAKEUP -> GPIO18 (high while touched, also wakes from deep sleep), SENSOR_3.3V and MCU_3.3V to 3.3 V.
Without a sensor Boo behaves as before. Driver: `boo_finger.cc`, protocol: `boo_finger_core.h`,
host test: `g++ -std=c++17 -I. tests/boo_finger_test.cc -o /tmp/t && /tmp/t`.

## Boo: wake word mode and power saving (2.16)

`/boo/set` and `self.boo.set` accept `{"wake_mode":0|1|2}`: 0 off, 1 always (default), 2 only while
USB power is present (VBUS of the power chip). Stored in NVS namespace `wake`, key `mode`. Without the wake word the audio
engine stops listening and the microphones, the I2S input and the codec close after 15 s; tapping
the screen and the BOOT button still start a conversation. Status: `"wake":{"text":...,"on":bool,"mode":n}`,
`"power":{...,"amp":bool}` shows whether the speaker amplifier is on (in idle it is switched off after 10 s
without sound, and on again before a conversation or notification). The screen-off state and deep sleep put the panel into sleep-in; deep sleep also
switches the motion sensor off. Host test: `g++ -std=c++17 -I. tests/boo_wake_mode_test.cc -o /tmp/w && /tmp/w`.

## Things to wear and use mode (2.19)

Feeding, washing and playing can bring one of 22 things (`boo_pet_items.h`, drawings with 256 colours in
`boo_pet_gear.cc`, positions per figure in `boo_pet_gear.h`). Finding one again raises its level up to 3,
every pet level brings a present. `{"pet":{"ziehe":n}}` puts a thing on or off. `use_mode` in `/boo/set`:
0 both, 1 assistant only (the pet rests), 2 pet only (no conversations, no wake word).

## Without a network (2.18)

If no known network answers within 15 s, the device becomes idle anyway and opens the pet mode. It
searches again every 3 (later 10) minutes for up to a minute and then goes through the normal start.
A tap on the usual screen searches at once, a second tap after "Kein Netz gefunden" enters the Wi-Fi
setup. `{"offline_test":1}` in `/boo/set` makes the next start act as if there were no network.

## Pet mode (2.17)

Swipe sideways on the screen to open or leave it. `boo_pet.h` holds the rules (host test
`tests/boo_pet_test.cc`), `boo_pet_view.h` the screen, `boo_pet_icons.*` the generated drawings.
The state is kept in NVS `pet/state`. The phone app uses `{"pet":{"do":"apfel"}}` and `{"say":"..."}`
in `/boo/set`, the status has a `pet` member, by voice the tools `self.pet.status` and `self.pet.care`.
