//
//  webUi.h
//  SoftAP + ESP32 WebServer for live data and SD log download
//

#ifndef webUi_h
#define webUi_h

#include <Arduino.h>

#ifndef WEB_AP_SSID
#define WEB_AP_SSID "CANserver"
#endif

#ifndef WEB_AP_PASS
#define WEB_AP_PASS "canserver"
#endif

#ifndef WEB_AP_IP_A
#define WEB_AP_IP_A 192
#define WEB_AP_IP_B 168
#define WEB_AP_IP_C 44
#define WEB_AP_IP_D 1
#endif

#ifndef WEB_WS_PORT
#define WEB_WS_PORT 81
#endif

bool webUiBegin();
void webUiLoop();

#endif
