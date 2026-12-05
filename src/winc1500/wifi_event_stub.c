#include <xc.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "main.h"         // access to dprintf and StreingBuf
#include "RTC.h"          // Code to set RTC based on NTP

#include "driver/include/m2m_wifi.h" // For Wi-Fi events (like M2M_WIFI_RESP_GET_SYS_TIME)
#include "socket/include/socket.h"   // For IP/DHCP events (like macro value 50)
#include "winc1500/driver/include/m2m_wifi.h" // Exposes M2M_WIFI_RESP_DNS_RESOLVE
#include "AutostartKos.h"// Stuff to capture autostart time

// Local 19.4.4 macro value 50 mapping for the DHCP IP Assigned event
#ifndef M2M_1944_IP_ASSIGNED
#define M2M_1944_IP_ASSIGNED    (50)
#endif

// Force exact 19.4.4 driver event alignment for asynchronous DNS replies
#ifndef M2M_WIFI_RESP_DNS_RESOLVE
#define M2M_WIFI_RESP_DNS_RESOLVE    (15) 
#endif
        
// Forward function declaration for your universal console output
extern void dprintf(const char *format, ...);

// Global and file-scope tracking variables
volatile bool g_ipAddressAssigned = false;
volatile bool g_systemTimeValid = false;
int WiFiConnected = 0;

static uint8_t NumAps = 0; 
static uint8_t current_scan_index = 0;

// Global structure variable to hold your last verified time payload
volatile tstrSystemTime g_last_validated_ntp_time;

// Application variables to track leased network configurations
uint32_t IpAddress = 0;
uint32_t DNS = 0;
uint32_t Gateway = 0;
uint32_t SubnetMask = 0;

// Global buffer strings used for command parsing outputs
char SSID[33] = {0};

void app_wifi_handle_events(uint8_t eventCode, void *p_eventData)
{
    // Declare all structural layout pointers at the absolute top of the function (C89 Standard compliance)
    tstrM2mWifiStateChanged *pstrState = NULL;
    tstrSystemTime *pstrTime = NULL;
    tstrM2MConnInfo *pstrConnInfo = NULL;
    tstrM2MIPConfig *pstrIPConfig = NULL;
    tstrM2mScanDone *pstrScanDone = NULL;
    tstrM2mWifiscanResult *pstrBssConfig = NULL;

    switch(eventCode) 
    {
        case M2M_WIFI_RESP_CON_STATE_CHANGED:
            pstrState = (tstrM2mWifiStateChanged *)p_eventData;
            WiFiConnected = (int)pstrState->u8CurrState; 
            
            if (pstrState->u8CurrState == M2M_WIFI_CONNECTED) 
            {
                // Request the internal stack to bind the DHCP client engines
                m2m_wifi_request_dhcp_client(); 
            }
            break;
            
        case M2M_1944_IP_ASSIGNED: 
            pstrIPConfig = (tstrM2MIPConfig *)p_eventData;
            
            IpAddress   = pstrIPConfig->u32StaticIP;
            DNS         = pstrIPConfig->u32DNS;
            Gateway     = pstrIPConfig->u32Gateway;
            SubnetMask  = pstrIPConfig->u32SubnetMask;
            g_ipAddressAssigned = true;
            

            dprintf("\r\n(APP)(INFO) DHCP IP Assigned Successfully!\r\n");
            dprintf("   IP Address : %u.%u.%u.%u\r\n",
                    (unsigned int)(IpAddress & 0xFF),
                    (unsigned int)((IpAddress >> 8) & 0xFF),
                    (unsigned int)((IpAddress >> 16) & 0xFF),
                    (unsigned int)((IpAddress >> 24) & 0xFF));

            // Query the chip's internal background SNTP clock tracking registers
            m2m_wifi_get_sytem_time();
            break;

        case M2M_WIFI_RESP_GET_SYS_TIME:
          pstrTime = (tstrSystemTime *)p_eventData;
            
            // Only capture and print if the year has successfully passed uninitialized boundaries
            if (pstrTime->u16Year > 0){
              dprintf("   EVENT: M2M_WIFI_SYS_TIME_EVENT\r\n");
              dprintf("WiFi System Time: %u-%02u-%02uT%02u:%02u:%02u\r\n",
                        pstrTime->u16Year, pstrTime->u8Month, pstrTime->u8Day,
                        pstrTime->u8Hour, pstrTime->u8Minute, pstrTime->u8Second);
              g_last_validated_ntp_time = *pstrTime;
              g_systemTimeValid = true;
              if (AutostartTimeState == AUTOSTART_TIME_REQUESTED){
                AutostartTime = *pstrTime;
                  AutostartTimeState = AUTOSTART_TIME_VALID;
              }
           }
            break;
            
        case M2M_WIFI_RESP_SCAN_DONE:
            pstrScanDone = (tstrM2mScanDone *)p_eventData;
            NumAps = pstrScanDone->u8NumofCh; 
            current_scan_index = 0; 
            
            dprintf("\r\nWi-Fi Scan Complete! Found %d networks.\r\n", NumAps);
            if (NumAps > 0) {
                m2m_wifi_req_scan_result(0);
            }
            break;
            
        case M2M_WIFI_RESP_SCAN_RESULT:
            pstrBssConfig = (tstrM2mWifiscanResult *)p_eventData;
            
            dprintf("  [%2d] RSSI: %3d dBm  SSID: %s\r\n", 
                    (int)current_scan_index, 
                    (int)pstrBssConfig->s8rssi, 
                    (char *)pstrBssConfig->au8SSID);
            
            current_scan_index++;
            if (current_scan_index < NumAps) {
                m2m_wifi_req_scan_result(current_scan_index);
            } else {
                current_scan_index = 0; 
                dprintf(">\r\n");
            }
            break;

        case M2M_WIFI_RESP_CONN_INFO:
            pstrConnInfo = (tstrM2MConnInfo *)p_eventData;
            strcpy(SSID, (char *)pstrConnInfo->acSSID);
            break;
            
        default:
            break;
    }
}
