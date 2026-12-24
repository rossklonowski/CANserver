//
//  pandaStream.h
//  Streams CAN frames over Wi-Fi with the Panda UDP protocol that the original
//  CANserver used, so tesLAX, ScanMyTesla and SavvyCAN can connect.
//  Protocol: https://github.com/joshwardell/CANserver/wiki/PandaProtocol
//

#ifndef pandaStream_h
#define pandaStream_h

#include <Arduino.h>
#include <can_common.h>

void pandaStreamBegin();
void pandaStreamLoop();
void pandaStreamFrame(const CAN_FRAME &frame, uint8_t busId);
bool pandaStreamClientConnected();

#endif
