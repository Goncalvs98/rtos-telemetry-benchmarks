# ESP32 RTOS Telemetry Node & Real-Time Benchmarks

![Status](https://img.shields.io/badge/status-work%20in%20progress-yellow)
![Target](https://img.shields.io/badge/MCU-ESP32-blue)
![RTOS](https://img.shields.io/badge/RTOS-FreeRTOS-orange)

> [!IMPORTANT]
> **Status: Active Engineering Development (Target Freeze: 2026-12-20)**
> Firmware and empirical benchmarks are being consolidated with physical bus captures and reproducible build files.

## Overview
Multi-task FreeRTOS edge telemetry node designed for deterministic data acquisition and industrial protocol integration, paired with an isolated dual-core jitter and IPC latency benchmark suite.

## Repository Structure
- `/firmware`: ESP32 FreeRTOS node (MAX6675 SPI, ADC, OLED I2C, Modbus/MQTT, local store-and-forward buffer).
- `/benchmarks`: Dual-core cycle-to-cycle jitter (1 kHz) and lock-free SPSC ring buffer IPC latency suite.
- `/docs/captures`: Annotated logic analyzer and oscilloscope captures (SPI, I2C, UART/Modbus).

## Key Measurements
| Metric | Result | Conditions |
|---|---|---|
| Cycle-to-cycle Jitter | `0.383 µs` | Core 1 RT task (1 kHz, 240 MHz) under Core 0 network load |
| IPC Latency (SPSC Ring Buffer) | `264 ns` | Lock-free cross-core transfer |

## Architecture & Pinout
*(Add architecture diagram and GPIO pinout table here)*

## Bench Failure Analysis
*(Short technical post-mortem of one real hardware/bus fault isolated and fixed on the bench)*

## Milestones
- [ ] Reproducible build configuration (pinned toolchain/SDK versions)
- [ ] 3+ annotated logic analyzer/oscilloscope bus captures
- [ ] Full statistical distribution plots (mean, std dev, p99, max)
- [ ] Architecture diagram, pinout table, and failure post-mortem
