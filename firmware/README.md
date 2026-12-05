# ESP32-S3 BMS firmware

Firmware for the 4S fault-tolerant BMS control board (ESP32-S3-WROOM-1), built with ESP-IDF. It runs three FreeRTOS tasks:

| Task | Rate | Core | Job |
|---|---|---|---|
| safety | 1 kHz | 1 | Reads every sensor, runs the fault state machine, drives the 8 inline/bypass switches |
| control | 10 Hz | 0 | Balancing decisions, SoH feature logging, runs the INT8 SoH model after a diagnostic test |
| telemetry | 4 Hz | 0 | Sends one JSON frame with a CRC-32 to the dashboard over USB |

Data only flows out of the safety task. The SoH model and the balancing logic can never affect a bypass or shutdown decision.

## Folder layout

```
firmware/
  CMakeLists.txt, sdkconfig.defaults   ESP-IDF project files
  main/
    bms_config.h            every limit, timing and calibration number
    bms_pins.h              pin map from the Board 2 schematic
    fault_state_machine.c/h safety state machine (plain C, unit tested)
    balancing.c/h           hysteresis balancing (plain C, unit tested)
    telemetry.c/h           dashboard frames with CRC-32 (plain C, unit tested)
    soh_features.c/h        the 2 ML inputs from a 2 A test discharge (plain C, unit tested)
    soh_model.cc/h          runs the INT8 model with TensorFlow Lite Micro
    bms_hal.h, bms_hal_esp32.c   ADC, GPIO and PWM for the ESP32-S3
    main.c                  starts the three tasks
  test/
    test_main.c, Makefile, check_frames.py   laptop tests, no board needed
```

The SoH model headers aren't copied into this folder. The build reads them straight from `../ml/models/c_headers/`, so after the model is retrained, the next build picks up the new headers.

## Laptop tests (no board needed)

```bash
cd firmware/test
make
```

Expected output ends with:

```
5733 checks, 0 failed
6 frames accepted, 0 rejected
```

The second line comes from running the test frames through the dashboard's own parser in `../dashboard/tools`. On a Mac, run `xcode-select --install` once if `make` isn't found.

## ESP-IDF build

1. Install the ESP-IDF extension for VS Code and use its installation manager to install ESP-IDF (v5.3 or newer).
2. Open the `firmware` folder on its own in VS Code (File > Open Folder). The extension builds whatever folder is open, so opening the repo root won't work.
3. Set the target to esp32s3 in the bottom bar, then click Build. From an ESP-IDF terminal this is the same as:
   ```bash
   idf.py set-target esp32s3
   idf.py build
   ```

The first build downloads esp-tflite-micro from the Espressif component registry, so it needs internet.

`BMS_SIMULATED_SENSORS` in `bms_config.h` is 1 by default, so any ESP32-S3 dev board can be flashed and will send telemetry from fake cells. Holding the BOOT button fakes an overheating cell 3. Set it to 0 for the real control board.

## Status

| Part | Status |
|---|---|
| Safety state machine, balancing, telemetry, SoH features | Written; 5,733 laptop checks pass |
| Hardware layer, task start-up, TFLite Micro wrapper | Written; builds with ESP-IDF; ran in the QEMU emulator |
| On-chip testing (ADC accuracy, PWM, loop timing, model inference) | Winter term, once the ESP32-S3 arrives |

## Before bring-up

| What | Where |
|---|---|
| Cell-sense gain (schematic now uses 0.62) and per-channel calibration | `CELL_SENSE_GAIN` in `bms_config.h`, `CELL_GAIN` / `CELL_OFFSET_V` in `bms_hal_esp32.c` |
| NTC and INA240 ADC pins, then the `*_FITTED` flags | `bms_pins.h`, `bms_config.h` |
| Shunt value (schematic now uses 5 mOhm) | `I_SENSE_SHUNT_OHM` in `bms_config.h` |
| Balancer direction | `BALANCE_FORWARD_ABOVE_HALF` in `bms_config.h` |
| Bypass dead time (measure VOM1271T turn-off, add 50 %) | `BYPASS_DEADTIME_TICKS` in `bms_config.h` |
