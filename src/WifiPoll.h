// WifiPoll.h

#ifndef WifiPoll_h
#define WifiPoll_h
#include <stdint.h>    // Defines standard types like uint8_t, uint16_t, uint32_t
#include <stdbool.h>   // Defines standard bool, true, and false


void WifiPoll(void); // Wifi stuff for main loop
void WifiDisplayUpdate(void); // Puts WF or blank on top left corner indicating if Wifi is connected

#endif

