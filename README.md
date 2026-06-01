# ESP32-S3 Environmental Monitoring System

This repository contains the firmware for a dual-node ESP32-S3 environmental
monitoring prototype for assisted in-home living.

## Project Structure

- `Sensor_Node_Project/` - ESP-IDF project for the sensor node. It reads the
  AHT21 temperature/humidity sensor, SCD41 CO2 sensor and HC-SR501 PIR motion
  sensor, then transmits the payload by ESP-NOW.
- `Control_Node_Project/` - ESP-IDF project for the control node. It receives
  ESP-NOW data, updates the TFT/LVGL graphical interface and triggers DFPlayer
  Mini spoken feedback.

## Main Hardware

- ESP32-S3 microcontroller boards
- AHT21 temperature and humidity sensor
- SCD41 CO2 sensor
- HC-SR501 PIR motion sensor
- 3.5 inch TFT LCD with LVGL interface
- DFPlayer Mini audio module and loudspeaker

## Build Notes

Each node is built as an independent ESP-IDF project. Open either project
folder in an ESP-IDF environment and use the normal ESP-IDF workflow:

```powershell
idf.py set-target esp32s3
idf.py build
idf.py flash monitor
```

Generated build folders and managed components are intentionally excluded from
Git. The committed `sdkconfig` files preserve the project configuration used
during prototype development.
