# PointingXHID

Based on T-vK ESP32 BLE Mouse 0.3.1:
https://github.com/T-vK/ESP32-BLE-Mouse

Local changes: separate mouse report ID 1 and Consumer Control report ID 2;
Mute / Volume Increment / Volume Decrement bits and mediaKey() API;
notification state for the additional input characteristic.
Original source and package metadata are preserved.
v14: Consumer report ID 2 uses a 16-bit usage array; mediaKey bit API maps to E2/E9/EA usages.
