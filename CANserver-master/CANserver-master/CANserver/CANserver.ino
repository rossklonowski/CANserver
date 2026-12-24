/*   
 *      This program has been modified from:
 *          CAN Server by Josh Wardell and Chris Whiteford
 *          http://www.jwardell.com/canserver/
 *   
 *      This file is to be downloaded onto the CAN server(master).   
 *   
 *      This program is made to read the CAN Bus of a Tesla Model 3.
 *      We use ESP-NOW for wireless communication between 2 ESP32 boards.
 *      The Slave board outputs to quad alphanumeric displays.
 *
 *      Board: Node32s
 *      (must press IO0 right button to start programming)
 *
 *      Modified by Ross Klonowski
*/

#include <stdio.h>
#include <string.h>
#include <WiFi.h>
#include <esp_now.h> // for ESP32 to ESP32 wifi communication
#include "sendHelper.h"
#include "carDataVariables.h"
#include "simulation.h"
#include "constants.h"
#include "payload.h"
#include "PriUint64.h"
#include "webUi.h"
#include "pandaStream.h"
#include "tlpSignals.generated.h"

#define LED1 1    //shared with serial tx - try not to use
#define LED2 2    //onboard blue LED

#define BITRATE 500000  //CAN bitrate, Tesla=500000

bool activeZeroToSixtyTime = false;
int totalZeroToSixtyTime = 0;
int currentTime_speed = 0;

static bool debug = false;
static bool serial_switch = false;
static int debug_counter = 0;
static bool simulation = false;

/////////////////////////    TIMERS    //////////////////////////
// up time timer
static int interval = 1000;
unsigned long previouscycle = 0;

// simulation timer
static int simulate_interval = 50;
unsigned long simulate_previous_cycle = 0; 

// sending im up message timer
static int intervalReceiver = 1000;
unsigned long previouscycleReceiver = 0;

// timer for since last ack to im up
long timeSinceLastReceiverPing = 0;
unsigned long millisAtLastPing = 0;
/////////////////////////    TIMERS    //////////////////////////

bool connectedToSlave = true;

unsigned long currentMillisSlave = millis();

void handle_received_data(payload payload) {
    switch (payload.can_id) {
        case 0x3E6 : // Received an Ack
            connectedToSlave = true;
            digitalWrite(LED2, LOW);

            timeSinceLastReceiverPing = 0;
            millisAtLastPing = millis();

            if (payload.double_value_1 == 0.0) {
                simulation = false;
            } else {
                simulation = true;
            }
        
            break;
    }
}

// callback function that tells us when data from Master is received
void OnDataRecv(const uint8_t * mac, const uint8_t *incomingData, int len) {

    payload new_data;
    memcpy(&new_data, incomingData, sizeof(new_data));

    handle_received_data(new_data); // decode message received and update data variables
}


// callback function - gives us feedback about the sent data
void OnDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
    if (status == ESP_NOW_SEND_SUCCESS) {
        // TODO track successes per second
    } else {
        // TODO track failures per second
    }
}

static uint32_t tlpExtractBitsLE(uint64_t data, uint8_t startBit, uint8_t bitLength) {
    if (bitLength == 0 || bitLength > 32 || startBit >= 64) {
        return 0;
    }
    uint64_t mask = (bitLength == 32) ? 0xFFFFFFFFull : ((1ull << bitLength) - 1ull);
    return (uint32_t)((data >> startBit) & mask);
}

static int32_t tlpSignExtend(uint32_t raw, uint8_t bitLength) {
    if (bitLength == 0 || bitLength >= 32) {
        return (int32_t)raw;
    }
    uint32_t signBit = 1u << (bitLength - 1);
    if (raw & signBit) {
        raw |= (~0u << bitLength);
    }
    return (int32_t)raw;
}

static void writeTlpDest(uint8_t dest, float value) {
    switch (dest) {
        case TLP_DEST_BATT_VOLTS:
            battVolts = value;
            break;
        case TLP_DEST_BATT_AMPS:
            battAmps = value;
            break;
        case TLP_DEST_REAR_TORQUE:
            rearTorque = (int)value;
            break;
        case TLP_DEST_CHARGE_LINE_VOLTAGE:
            chargeLineVoltage = value;
            break;
        case TLP_DEST_CHARGE_LINE_CURRENT:
            chargeLineCurrent = value;
            break;
        case TLP_DEST_CHARGE_LINE_POWER:
            chargeLinePower = value;
            break;
        case TLP_DEST_SOC_UI:
            socAVE = value;
            break;
        case TLP_DEST_BATT_TEMP_PCT:
            battTempPct = value;
            break;
        case TLP_DEST_MIN_BATT_TEMP:
            minBattTemp = value;
            break;
        case TLP_DEST_MAX_BATT_TEMP:
            maxBattTemp = value;
            break;
        case TLP_DEST_BATTERY_COOL_TARGET:
            batteryCoolTarget = value;
            break;
        case TLP_DEST_BATTERY_HEAT_TARGET:
            batteryHeatTarget = value;
            break;
        case TLP_DEST_MAX_REGEN:
            maxRegen = value;
            break;
        case TLP_DEST_MAX_DISCHARGE:
            maxDischarge = value;
            break;
        case TLP_DEST_TEMP_COOLANT_BAT_INLET:
            tempCoolandBatInlet = value;
            break;
        case TLP_DEST_TEMP_COOLANT_PT_INLET:
            tempCoolandBatPTlet = value;
            break;
        case TLP_DEST_NOMINAL_FULL_PACK_ENERGY:
            nominalFullPackEnergy = value;
            break;
        case TLP_DEST_NOMINAL_ENERGY_REMAINING:
            nominalEnergyRemaining = value;
            break;
        case TLP_DEST_ENERGY_BUFFER:
            energyBuffer = value;
            break;
        case TLP_DEST_EXPECTED_ENERGY_REMAINING:
            expectedEnergyRemaining = (int)value;
            break;
        case TLP_DEST_UI_SPEED:
            UIspeed = value;
            break;
        case TLP_DEST_FRONT_POWER:
            frontPower = value;
            break;
        case TLP_DEST_FRONT_POWER_LIMIT:
            frontPowerLimit = value;
            break;
        case TLP_DEST_REAR_POWER:
            rearPower = value;
            break;
        case TLP_DEST_REAR_POWER_LIMIT:
            rearPowerLimit = value;
            break;
        case TLP_DEST_CABIN_TEMP:
            cabin_temp = (int)value;
            break;
        case TLP_DEST_CABIN_HUMIDITY:
            cabin_humidity = (int)value;
            break;
        case TLP_DEST_FRONT_INVERTER_TEMP:
            frontInverterTemp = value;
            break;
        case TLP_DEST_REAR_INVERTER_TEMP:
            rearInverterTemp = value;
            break;
        case TLP_DEST_ODOMETER:
            odometer = value;
            break;
        case TLP_DEST_COOLANT_FLOW_BAT:
            coolantFlowBatActual = value;
            break;
        case TLP_DEST_COOLANT_FLOW_PT:
            coolantFlowPTActual = value;
            break;
        case TLP_DEST_DISPLAY_ON:
            displayOn = (int)value;
            break;
        default:
            break;
    }
}

static void decodeTlpFrame(const CAN_FRAME &message) {
    bool packUpdated = false;

    for (uint16_t i = 0; i < TLP_SIGNAL_COUNT; i++) {
        TlpSignalDef def;
        memcpy_P(&def, &TLP_SIGNALS[i], sizeof(def));

        if (def.can_id != message.id) {
            continue;
        }
        if (message.length < def.min_dlc) {
            continue;
        }
        if ((def.flags & TLP_FLAG_LITTLE_ENDIAN) == 0) {
            continue;
        }
        if (def.flags & TLP_FLAG_HAS_MUX) {
            uint32_t mux = tlpExtractBitsLE(message.data.uint64, def.mux_start_bit, def.mux_bit_length);
            if (mux < def.mux_min || mux > def.mux_max) {
                continue;
            }
        }

        uint32_t raw = tlpExtractBitsLE(message.data.uint64, def.start_bit, def.bit_length);
        float physical;
        if (def.flags & TLP_FLAG_SIGNED) {
            physical = (float)tlpSignExtend(raw, def.bit_length) * def.factor + def.offset;
        } else {
            physical = (float)raw * def.factor + def.offset;
        }

        writeTlpDest(def.dest, physical);
        if (def.dest == TLP_DEST_BATT_VOLTS || def.dest == TLP_DEST_BATT_AMPS) {
            packUpdated = true;
        }
    }

    if (packUpdated) {
        battPower = battVolts * battAmps;
    }
}


void setup(){

    pinMode(LED2, OUTPUT); // configure blue LED
    digitalWrite(LED2, HIGH);

    Serial.begin(115200);
    delay(100);
    Serial.println("Starting setup");

    // uint64_t x = 85964712;
    // Serial.print(PriUint64<DEC>(x));
    // Serial.print("\n");


    Serial.println("setup: CAN...");
    // Do not call CAN0.begin(): esp32_can's ESP32CAN::init() is missing a return and
    // falls through into beginAutoSpeed(), which re-enters _init() with a trashed
    // this pointer (LoadProhibited @ EXCVADDR 0x4). Same sequence begin() uses:
    CAN0._init();
    CAN_cfg.speed = (CAN_speed_t)(BITRATE / 1000);
    {
        extern volatile uint32_t needReset;
        needReset = 0;
    }
    CAN_init();
    CAN0.watchFor(); // then let everything else through anyway


    // SoftAP first (do not WiFi.mode(OFF) afterward — that caused boot loops)
    Serial.println("setup: web UI / SoftAP...");
    webUiBegin();
    pandaStreamBegin();

    Serial.println("setup: ESP-NOW...");
    if (esp_now_init() != ESP_OK) {
        Serial.println("Error initializing ESP-NOW");
    } else {
        esp_now_register_recv_cb(OnDataRecv);
        esp_now_register_send_cb(OnDataSent);

        esp_now_peer_info_t peerInfo;
        memset(&peerInfo, 0, sizeof(peerInfo));
        peerInfo.channel = WiFi.channel() ? WiFi.channel() : 1;
        peerInfo.encrypt = false;

        memcpy(peerInfo.peer_addr, receiverMacAddress, 6);
        if (esp_now_add_peer(&peerInfo) != ESP_OK) {
            Serial.println("Failed to add ESP-NOW peer");
        }
    }

    Serial.println("Completed Setup");
    Serial.println("SoftAP: CANserver / canserver -> http://192.168.44.1");
    Serial.println("Home WiFi: set SSID in Settings. OTA hostname canserver, password canserver");

}

void loop() {

    unsigned long currentMillis = millis();
    timeSinceLastReceiverPing = currentMillis - millisAtLastPing;
    if (timeSinceLastReceiverPing > 2000) {
        if (connectedToSlave) {
            connectedToSlave = false;    
        }
        if (connectedToSlave == false) {
            digitalWrite(LED2, HIGH);
        }
    }

    if (simulation) {
        unsigned long simulate_millis = millis();
        if (simulate_millis - simulate_previous_cycle >= simulate_interval) {
            simulate_previous_cycle = simulate_millis;
            simulate();
        }
    }

    unsigned long up_time_currentMillis = millis();
    if (up_time_currentMillis - previouscycle >= interval) {
        previouscycle = up_time_currentMillis;
        masterUpTime = masterUpTime + 1;
        sendToDisplay(receiverMacAddress, 0x3E7, masterUpTime);
    }

    unsigned long you_up_millis = millis();
    if (you_up_millis - previouscycleReceiver >= intervalReceiver) {
        previouscycleReceiver = you_up_millis;
        // digitalWrite(LED2, !digitalRead(LED2)); // flash led for loop iter
        sendToDisplay(receiverMacAddress, 0x3E6, 1); // ask slave if they are up
    }

    webUiLoop();
    pandaStreamLoop();

    // Keep ESP-NOW on the same channel as SoftAP/STA. Home WiFi can move the radio.
    {
        static uint8_t lastEspNowChannel = 0;
        uint8_t ch = WiFi.channel();
        if (ch >= 1 && ch <= 14 && ch != lastEspNowChannel) {
            esp_now_del_peer(receiverMacAddress);
            esp_now_peer_info_t peerInfo;
            memset(&peerInfo, 0, sizeof(peerInfo));
            peerInfo.channel = ch;
            peerInfo.encrypt = false;
            memcpy(peerInfo.peer_addr, receiverMacAddress, 6);
            if (esp_now_add_peer(&peerInfo) == ESP_OK) {
                lastEspNowChannel = ch;
                Serial.print("ESP-NOW channel ");
                Serial.println(ch);
            }
        }
    }

    // can message processing follows
    CAN_FRAME message;

    // Take everything that is waiting: one loop pass can cost a millisecond or more.
    for (int handled = 0; handled < 320 && CAN0.read(message); handled++) {
        lastCanMillis = millis();
        canSeen = true;
        pandaStreamFrame(message, 0);
        // A live bus plus tesLAX can keep this drain busy. Give the page and
        // the Panda heartbeat a turn before the queue is empty.
        if ((handled & 31) == 31) {
            webUiLoop();
            pandaStreamLoop();
        }

        if (debug) {
            Serial.print("message ID(hex): ");
            Serial.print(message.id, HEX);
            
            Serial.print(" message length(dec): ");
            Serial.print(message.length, DEC);
        
            for (int i = 0; i < message.length; i++) {
                Serial.print("byte ");
                Serial.print(i);
                Serial.print(": ");
                Serial.print(message.data.byte[i], HEX);
                Serial.print(" ");
            }
            Serial.print("\n");
        }

        decodeTlpFrame(message);
        
        if (connectedToSlave) {
            switch (message.id) {
                case 0x132: // HVBattAmpVolt
                    sendToDisplay(receiverMacAddress, 0x132, battVolts, battAmps, battPower);
                    
                    break;
                    
                case 0x1D8: // RearTorque

                    break;

                case 0x264: // charge line
                    sendToDisplay(receiverMacAddress, 0x264, chargeLineCurrent, chargeLineVoltage, chargeLinePower);
                    
                    break;

                case 0x267: // DI_vehicleEstimates

                    break;

                case 0x292: // BMS_SOC 
                    sendToDisplay(receiverMacAddress, 0x292, socAVE, battTempPct);

                    break;

                case 0x312: // BMSthermal
                    sendToDisplay(receiverMacAddress, 0x312, minBattTemp, maxBattTemp, batteryCoolTarget, batteryHeatTarget);

                    break;

                case 0x252: // 
                    sendToDisplay(receiverMacAddress, 0x252, maxDischarge, maxRegen);

                    break;

                case 0x352: // BMS_energyStatus
                    sendToDisplay(receiverMacAddress, 0x352, nominalEnergyRemaining, nominalFullPackEnergy, energyBuffer);

                    break;

                case 0x2E5: // frontinverterpower
                    sendToDisplay(receiverMacAddress, 0x2E5, frontPower, frontPowerLimit);
                    
                    break;

                case 0x266: // rearinverterpower
                    sendToDisplay(receiverMacAddress, 0x266, rearPower, rearPowerLimit);
                    
                    break;

                case 0x376: // frontInverterTemps
                    sendToDisplay(receiverMacAddress, 0x376, frontInverterTemp);
                    break;

                case 0x243: // cabin temp (keep legacy display id 0x383)
                    sendToDisplay(receiverMacAddress, 0x383, cabin_temp);
                    break;

                case 0x315: // rearInverterTemps
                    sendToDisplay(receiverMacAddress, 0x315, rearInverterTemp);
                    break;

                case 0x383: // cabin humidity (keep legacy display id 0x2B3)
                    sendToDisplay(receiverMacAddress, 0x2B3, cabin_humidity);
                    break;

                case 0x3B6: // odometer
                    sendToDisplay(receiverMacAddress, 0x3B6, odometer);
        
                    break; 

                case 0x241: // cooland
                    sendToDisplay(receiverMacAddress, 0x241, coolantFlowBatActual, coolantFlowPTActual);
        
                    break; 

                case 0x321: // coolant temps
                    sendToDisplay(receiverMacAddress, 0x321, tempCoolandBatInlet, tempCoolandBatPTlet);
        
                    break; 

                default:
                    
                    break;
            }
        }
    }
}
