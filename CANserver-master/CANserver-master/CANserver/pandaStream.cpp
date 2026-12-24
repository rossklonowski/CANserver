//
//  pandaStream.cpp
//
//  Clients send "hello" (v1, every frame) or "ehllo" (v2, filtered) to UDP port 1338
//  and repeat it as a heartbeat. Frames go back as 16-byte records, up to 48 per packet.
//  This device only listens to the car: requests to transmit onto the bus are ignored.
//

#include "pandaStream.h"

#include <WiFi.h>
#include <WiFiUdp.h>

#ifndef PANDA_CAN_BITRATE
#define PANDA_CAN_BITRATE 500000
#endif

static const uint16_t PANDA_PORT = 1338;
static const uint32_t CLIENT_TIMEOUT_MS = 10000;
static const uint8_t FRAMES_PER_PACKET = 48;
static const uint8_t MAX_FILTERS = 128;
static const uint8_t INTERNAL_BUS = 15;

struct PandaRecord {
    uint32_t f1;
    uint32_t f2;
    uint8_t data[8];
};

struct PandaFilter {
    uint8_t bus;
    uint16_t id;
};

static WiFiUDP udp;
static bool udpReady = false;
static bool clientActive = false;
static bool clientV2 = false;
static bool sendAll = false;
static IPAddress clientIP;
static uint16_t clientPort = 0;
static uint32_t lastHeartbeat = 0;
// Captured from the packet being handled. beginPacket() can overwrite WiFiUDP's remote.
static IPAddress packetIP;
static uint16_t packetPort = 0;

static PandaFilter filters[MAX_FILTERS];
static uint8_t filterCount = 0;

static PandaRecord outBuf[FRAMES_PER_PACKET];
static uint8_t outCount = 0;

static uint32_t framesSent = 0;
static uint32_t framesAtRateMark = 0;
static uint16_t framesPerSecond = 0;
static uint32_t rateMarkMillis = 0;

static void flushFrames() {
    if (!outCount || !clientActive) {
        outCount = 0;
        return;
    }
    udp.beginPacket(clientIP, clientPort);
    udp.write((const uint8_t *)outBuf, outCount * sizeof(PandaRecord));
    udp.endPacket();
    framesSent += outCount;
    outCount = 0;
}

static void queueRecord(uint32_t id, bool extended, uint8_t bus, uint8_t len, const uint8_t *data) {
    PandaRecord &r = outBuf[outCount++];
    r.f1 = extended ? ((id << 3) | 0x04) : (id << 21);
    r.f2 = (len & 0x0F) | (bus << 4);
    memset(r.data, 0, sizeof(r.data));
    if (len) {
        memcpy(r.data, data, len > 8 ? 8 : len);
    }
    if (outCount >= FRAMES_PER_PACKET) {
        flushFrames();
    }
}

// Internal bus frames (bus 15) carry the device's own status.
static void sendInternal(uint16_t id, const uint8_t *data, uint8_t len) {
    queueRecord(id, false, INTERNAL_BUS, len, data);
    flushFrames();
}

static void sendAck() {
    sendInternal(0x06, NULL, 0);
}

static void sendDeviceInfo() {
    uint8_t d[8] = {0};
    uint32_t speed = PANDA_CAN_BITRATE / 5000; // 5 kbit/s units, as the original firmware reported
    d[0] = 0x01;                                // CAN 0 enabled, CAN 1 absent
    d[1] = (uint8_t)speed;
    d[3] = (uint8_t)(framesPerSecond & 0xFF);
    d[4] = (uint8_t)(framesPerSecond >> 8);
    sendInternal(0x502, d, 8);
}

static bool sameClient() {
    return clientActive && packetIP == clientIP && packetPort == clientPort;
}

static void refreshHeartbeat() {
    lastHeartbeat = millis();
}

static void startClient(bool v2) {
    bool takeover = clientActive && !sameClient();
    clientActive = true;
    clientV2 = v2;
    sendAll = !v2;
    clientIP = packetIP;
    clientPort = packetPort;
    refreshHeartbeat();
    filterCount = 0;
    outCount = 0;
    Serial.print("panda: client ");
    Serial.print(clientIP);
    if (takeover) {
        Serial.println(v2 ? " took over (v2)" : " took over (v1)");
    } else {
        Serial.println(v2 ? " connected (v2)" : " connected (v1)");
    }
    if (v2) {
        sendAck();
    }
}

static bool passesFilters(uint8_t bus, uint16_t id) {
    if (sendAll) {
        return true;
    }
    for (uint8_t i = 0; i < filterCount; i++) {
        if (filters[i].id == id && (filters[i].bus == 0xFF || filters[i].bus == bus)) {
            return true;
        }
    }
    return false;
}

static void addFilters(const uint8_t *p, int len) {
    for (int i = 1; i + 2 < len; i += 3) {
        uint16_t id = ((uint16_t)p[i + 1] << 8) | p[i + 2];
        bool known = false;
        for (uint8_t f = 0; f < filterCount; f++) {
            if (filters[f].bus == p[i] && filters[f].id == id) {
                known = true;
                break;
            }
        }
        if (!known && filterCount < MAX_FILTERS) {
            filters[filterCount].bus = p[i];
            filters[filterCount].id = id;
            filterCount++;
        }
    }
}

static void removeFilters(const uint8_t *p, int len) {
    for (int i = 1; i + 2 < len; i += 3) {
        uint16_t id = ((uint16_t)p[i + 1] << 8) | p[i + 2];
        for (uint8_t f = 0; f < filterCount; f++) {
            if (filters[f].bus == p[i] && filters[f].id == id) {
                filters[f] = filters[--filterCount];
                break;
            }
        }
    }
}

static void handlePacket(const uint8_t *p, int len) {
    if (len <= 0) {
        return;
    }

    packetIP = udp.remoteIP();
    packetPort = udp.remotePort();

    bool helloV1 = len >= 5 && !memcmp(p, "hello", 5);
    bool helloV2 = len >= 5 && !memcmp(p, "ehllo", 5);
    if (helloV1 || helloV2) {
        // Original AsyncUDP firmware bound the stream to whoever last sent a packet.
        // A hello from any sender takes over; a repeat from the current client is a heartbeat.
        if (sameClient()) {
            refreshHeartbeat();
            // A v1 heartbeat from a v2 client still counts; the session keeps its mode.
        } else {
            startClient(helloV2);
        }
        return;
    }

    if (!sameClient()) {
        return;
    }
    // Filter, bye, and any other packet from the active client keeps the session alive.
    refreshHeartbeat();

    if (len >= 3 && !memcmp(p, "bye", 3)) {
        flushFrames();
        clientActive = false;
        Serial.println("panda: client disconnected");
        return;
    }

    switch (p[0]) {
        case 0x0F:
            addFilters(p, len);
            if (clientV2) {
                sendAck();
            }
            break;
        case 0x0E:
            removeFilters(p, len);
            break;
        case 0x18:
            filterCount = 0;
            sendAll = false;
            break;
        case 0x0C:
            sendAll = true;
            break;
        default:
            // Anything else, including Panda transmit requests, is ignored.
            break;
    }
}

void pandaStreamBegin() {
    udpReady = udp.begin(PANDA_PORT) == 1;
    Serial.println(udpReady ? "panda: listening on UDP 1338" : "panda: could not open UDP 1338");
    rateMarkMillis = millis();
}

static void drainUdp() {
    while (udp.parsePacket() > 0) {
        uint8_t buf[256];
        int n = udp.read(buf, sizeof(buf));
        handlePacket(buf, n);
    }
}

void pandaStreamLoop() {
    if (!udpReady) {
        return;
    }
    // The CAN-drain yield path also calls this, so empty the UDP mailbox every time.
    drainUdp();

    uint32_t now = millis();
    if (now - rateMarkMillis >= 1000) {
        framesPerSecond = (uint16_t)min((uint32_t)0xFFFF, framesSent - framesAtRateMark);
        framesAtRateMark = framesSent;
        rateMarkMillis = now;
        if (clientActive) {
            sendDeviceInfo();
        }
    }

    flushFrames();
    // Sends can take long enough for another heartbeat to land.
    drainUdp();

    now = millis();
    if (clientActive && now - lastHeartbeat > CLIENT_TIMEOUT_MS) {
        clientActive = false;
        outCount = 0;
        Serial.println("panda: client timed out");
    }
}

void pandaStreamFrame(const CAN_FRAME &frame, uint8_t busId) {
    if (!clientActive) {
        return;
    }
    uint16_t id = (uint16_t)(frame.id & 0x7FF);
    if (!frame.extended && !passesFilters(busId, id)) {
        return;
    }
    if (frame.extended && !sendAll) {
        return;
    }
    queueRecord(frame.extended ? frame.id : id, frame.extended, busId, frame.length, frame.data.byte);
}

bool pandaStreamClientConnected() {
    return clientActive;
}
