#include "esp32_can.h"

//Set these to the proper pin numbers for you board. Set by default to correct for EVTV ESP32-Due
             //rxpin       txpin
ESP32CAN CAN0(GPIO_NUM_16, GPIO_NUM_17);

// CANserver (Josh Wardell) uses the ESP32 built-in controller only.
// Do not construct an SPI CAN object here — CS=5 is the SD card on that board,
// and a missing return in init() plus this global made boot panics worse to diagnose.
//MCP2517FD CAN1(5, 27);
//MCP2515 CAN1(5, 27);