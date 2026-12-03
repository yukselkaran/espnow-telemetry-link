# espnow-telemetry-link

A one-way telemetry link between two ESP32 boards using **ESP-NOW**.

One board acts as the car and broadcasts fake vehicle data. The other acts as the pit side: it receives the data, checks it and prints it. The goal is to try out the radio part of a Formula Student Driverless telemetry system on the bench and measure the link quality (signal strength and packet loss).

## How it works

```
[ sender ]  --- ESP-NOW broadcast (2.4 GHz) --->  [ receiver ]  --- USB --->  computer
  car side        10 packets per second             pit side
```

- **One-way:** The sender broadcasts packets to everyone and never waits for a reply. Under the rules, no wireless commands may be sent to the car during a run; telemetry only flows from the car to the pit.
- **Integrity check:** Every packet ends with a CRC16 checksum. Packets corrupted on the way are dropped by the receiver.
- **Loss tracking:** Every packet carries a sequence number. The receiver counts lost packets from the skipped numbers.

## Requirements

- 2 × ESP32-S3 development boards
- 2 × USB-C data cables
- Arduino IDE 2 with the **esp32 by Espressif Systems** board package

## Setup

1. In Arduino IDE, install **esp32 by Espressif Systems** from the Boards Manager.
2. Select **ESP32S3 Dev Module** as the board.
3. Set *Tools → USB CDC On Boot* to **Disabled** (when the cable is plugged into the board's UART/COM port).
4. Upload `sender/sender.ino` to the first board.
5. Upload `receiver/receiver.ino` to the second board.
6. Open the receiver's serial monitor at **115200 baud**.

> Make sure the right port is selected before each upload. Uploading two sketches to the same board one after the other overwrites the first.

After uploading, the sender can be unplugged from the computer and powered from a power bank. The code stays on the board and starts automatically on every power-up.

## Packet format

**17 bytes** in total, little-endian.

| Field | Type | Bytes | Description |
|---|---|---|---|
| `magic` | uint16 | 2 | Fixed `0xA55A`, marks the packet as ours |
| `version` | uint8 | 1 | Format version (1) |
| `type` | uint8 | 1 | Packet type (1 = test) |
| `seq` | uint16 | 2 | Sequence number, +1 every packet |
| `timeMs` | uint32 | 4 | Sender uptime in milliseconds |
| `speedKmh` | uint8 | 1 | Speed (km/h) |
| `steering` | int8 | 1 | Steering angle in half-degree units (left is positive) |
| `asState` | uint8 | 1 | Autonomous system state (3 = Driving) |
| `tempX10` | int16 | 2 | Temperature × 10 (253 = 25.3 °C) |
| `crc` | uint16 | 2 | CRC16-CCITT of the previous 15 bytes |

Speed, steering and temperature are **fake** values for now; the sender generates them itself. In the next stage they will be read from the car's CAN bus.

## Output

The receiver prints one line per packet:

```
seq=  106 speed= 20 km/h steering=-19.5 temp=26.1 C AS=Driving RSSI=-17 dBm
```

and a summary every 5 seconds:

```
----- SUMMARY good=… crc_bad=… lost_in_air=… loss=…% -----
```

| Field | Meaning |
|---|---|
| `RSSI` | Signal strength (dBm). Closer to zero is stronger; the link drops at around −90 |
| `good` | Packets received intact |
| `crc_bad` | Packets that arrived corrupted |
| `lost_in_air` | Packets that never arrived |
| `loss` | Loss rate (%) |

For testing, the sender deliberately corrupts one in every 50 packets (seq 49, 99, 149…); these are counted as `crc_bad`. To turn this off, set `CORRUPT_TEST = false` in `sender.ino`.

## First results

- With the two boards side by side, signal strength is about **−17 dBm**.
- Deliberately corrupted packets (e.g. seq 99) were caught by the CRC check and dropped.

## Next steps

- [ ] Range test: measure RSSI and loss rate at different distances and behind obstacles
- [ ] Replace the fake temperature with the ESP32's internal temperature sensor
- [ ] Add a message authentication code (MAC) to reject forged packets
- [ ] Read and forward real CAN messages using CAN transceiver modules

## Folder structure

```
espnow-telemetry-link/
├── sender/sender.ino       # car side: generates fake data and broadcasts it
├── receiver/receiver.ino   # pit side: receives, checks and prints
└── README.md
```
