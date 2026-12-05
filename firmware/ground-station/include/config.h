#pragma once

#include <cstddef>
#include <cstdint>

#ifndef MKA_TEST_INJECTION
#define MKA_TEST_INJECTION 0
#endif

#ifndef MKA_BENCH_TRANSCEIVER
#define MKA_BENCH_TRANSCEIVER 0
#endif

#ifndef MKA_AUTO_ARM_ON_BOOT
#define MKA_AUTO_ARM_ON_BOOT 1
#endif

#ifndef MKA_SD_ENABLED
#define MKA_SD_ENABLED 0
#endif

namespace config {
constexpr char version[] = "0.2.0";
constexpr char ssid[] = "MKA-Control";
constexpr char stationIp[] = "192.168.4.1";
constexpr uint16_t httpPort = 80;
constexpr uint8_t maxWifiClients = 4;
constexpr uint8_t maxSseClients = 4;
constexpr uint32_t heartbeatMs = 15000;
constexpr int uartRx = 16;
constexpr int uartTx = 17;
constexpr int radioAux = 4;
constexpr int radioM0 = 25;
constexpr int radioM1 = 26;
constexpr uint8_t radioChannel = 0x17;
constexpr bool transceiver = MKA_BENCH_TRANSCEIVER;
constexpr bool autoArmOnBoot = transceiver && MKA_AUTO_ARM_ON_BOOT == 1;
constexpr uint32_t uartBaud = 9600;
constexpr size_t uartRxBytes = 2048;
constexpr uint32_t frameIdleMs = 1500;
constexpr uint8_t spacecraft = 1;
constexpr bool injection = MKA_TEST_INJECTION;
constexpr bool packetRssi = transceiver && !injection;
constexpr uint32_t sampleIntervalMs = 5000;
constexpr uint8_t imuRawOnly = 0;
constexpr uint8_t imuBench = 1;
constexpr double benchGyroDegPerCount = 0.01;
constexpr double benchAccelMetersPerSecondSquaredPerCount = 0.01;
constexpr uint8_t imuProfile = injection ? imuBench : imuRawOnly;

constexpr bool sdEnabled = MKA_SD_ENABLED;
constexpr int sdSck = 18, sdMiso = 19, sdMosi = 23, sdCs = 13;
constexpr uint32_t sdFrequency = 4000000;
constexpr uint8_t sdQueue = 24;
constexpr uint32_t sdSegmentBytes = 1024 * 1024;
constexpr uint32_t sdLastSegment = 999999;

constexpr size_t inputQueue = 32;
constexpr size_t ramRecords = 64;
constexpr size_t segmentCount = 8;
constexpr size_t segmentRecords = 128;
constexpr size_t writeBatch = 8;
constexpr uint32_t flushIntervalMs = 5000;
constexpr size_t maxHistoryPage = 16;
}  // namespace config
