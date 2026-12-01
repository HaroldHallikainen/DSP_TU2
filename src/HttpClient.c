#include <xc.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "HttpClient.h"
#include "winc1500/socket/include/socket.h"
#include "winc1500/driver/include/m2m_wifi.h"
#include "fifo8.h"
#include "main.h" // Access to lillisecond counter
#include "winc1500/socket/include/socket.h"


void http_client_socket_cb(SOCKET sock, uint8 u8Msg, void *pvMsg);
void http_client_dns_cb(uint8_t *pu8HostName, uint32_t u32IPAddress);





// GLOBAL EXPORTED VARIABLES (Fully visible to wifi_event_stub.c)
volatile uint8_t g_http_state = STATE_HTTP_IDLE; 
// 4. Generate the string array allocation
#define DEFINE_STRING(state) #state,
const char* HttpStateString[] = {
    HTTP_STATE_LIST(DEFINE_STRING)
};
#undef DEFINE_STRING

uint32_t g_server_ip = 0;


uint8_t g_socket_rx_buffer[4096] __attribute__((aligned(4)));

static SOCKET g_web_socket = -1;
static char g_host_name[64] = {0};
static char g_file_path[128] = {0};
static volatile uint32_t g_pacing_start_time = 0;

// Instantiate the global pointer shared with your header file
Fifo8_t *g_http_audio_fifo = NULL;


bool g_audio_gate_open = false; // Public global declaration matching your header!
static bool g_auto_loop_enabled = false;
volatile bool g_recv_data_ready = false;
volatile bool g_handshake_complete = false;
static volatile bool g_recv_command_pending = false; // Rigid hardware-level command gate
// File-scope volatile pacing lifelines to survive high-speed task returns
static volatile uint32_t g_last_recv_prime_time = 0;
static volatile bool g_waiting_for_pacing = false;
// File-scope volatile pacing lifeline to survive high-speed task returns
static volatile uint32_t g_last_hardware_recv_time = 0;
static volatile uint32_t g_packet_wait_start_ticks = 0;
static volatile uint32_t g_cooldown_start_ticks = 0;
volatile bool g_winc_recv_pending = false; 
volatile bool g_winc_socket_closed_confirmed = false;
uint32_t g_http_stream_core_ticks = 0;
extern uint32_t g_http_stream_core_ticks; 


#define HTTP_SEND_TIMEOUT_MS     1500  // 1.5 Second transmission safety guard
#define WINC_RECOVERY_PACING_MS  15    // Minimum required gap between physical SPI commands
#define HTTP_STREAM_WATCHDOG_MS  2000  // 2-Second threshold for mid-stream stalls
#define DATA_FIFO_SIZE 65536          // FIFO using fifo8 for buffer between http and dsp



static uint8_t g_consecutive_errors = 0;
#define MAX_ALLOWED_ERRORS   3
// Lower this to 1024 bytes so it unmutes instantly on the first network block!
#define WATERMARK_THRESHOLD    1024  




/* ==========================================================================
   Public Config and Control Utilities
   ========================================================================== */
void HttpSetAutoLoop(bool enable) {
    g_auto_loop_enabled = enable;
    dprintf("(HTTP) Dynamic Loop-Back Toggle Set To: %s\r\n", enable ? "ENABLED" : "DISABLED");
}

bool HttpGetAutoLoopState(void) {
    return g_auto_loop_enabled;
}

void HttpResetErrorCount(void) {
    g_consecutive_errors = 0;
}

bool HttpIsAudioMuted(void) {
    return !g_audio_gate_open;
}


// =============================================================================
// ATOMIC INTERRUPT-SAFE CLOCK ACCESS LAYER
// Prevents 80 kHz Timer 2 split-state read collisions on your 200 MHz core!
// =============================================================================


// High-speed local baseline writer
static inline void SetSafeWatchdogBaseline(uint32_t new_time) {
    uint32_t status = __builtin_disable_interrupts();
    g_last_recv_prime_time = new_time;
    if ((status & 1) != 0) __builtin_enable_interrupts();
}


// =============================================================================
// SYSTEM SINGLE-SHOT INITIALIZATION (Call once during system bootup)
// =============================================================================
void HttpClientInit(void) {
    if (g_http_audio_fifo == NULL) {
        g_http_audio_fifo = Fifo8Create(65536);
        if (g_http_audio_fifo == NULL) {
            while(1); 
        }
    }

    // =========================================================================
    // REGISTER THE CALLBACK HOOKS WITH THE WINC1500
    // Tells the hardware driver exactly which functions to execute when 
    // network events (like DNS resolution or data packets) arrive!
    // =========================================================================
    // Arguments: (SocketCallbackFunction, DnsCallbackFunction)
    registerSocketCallback(http_client_socket_cb, (tpfAppResolveCb)http_client_dns_cb);
}

// =============================================================================
// INLINE VOLATILE-SAFE FIFO OPERATIONS
// Bypasses external object binaries to guarantee complete compiler optimization
// consistency across the asynchronous network and interrupt threads!
// =============================================================================
// Internal high-speed injection function locked to this module file
static inline uint16_t HttpClientFifoPut(Fifo8_t *fifo, char data) {
    if (fifo->BufFree > 0) {
        fifo->buffer[fifo->IndexIn] = data;
        fifo->IndexIn = (fifo->IndexIn + 1) % fifo->FifoSize;
        fifo->BufFull++;
        fifo->BufFree--;
        return 0; // Success
    }
    return 1; // Full
}

// Redirect internal network payload engine to use the module-safe input wrapper
#define fifo_put_byte(byte)     HttpClientFifoPut(g_http_audio_fifo, (char)(byte))

bool HttpAudioByteAvailable(void) {
    if (g_http_audio_fifo == NULL) return false;

    // Direct read straight from RAM memory
    uint32_t current_buffered_bytes = HttpAudioFullCount();

    if (!g_audio_gate_open) {
        // Open the unmuted decoder rails once the 4-second reservoir is filled
//        if (current_buffered_bytes >= 32768) {
        if (current_buffered_bytes > 0) {    // TEST CODE. START AUDIO OUTPUT EARLY.
            g_audio_gate_open = true;
            dprintf("(HTTP) Massive 4-Second Cushion Buffered. Unmuting AFSK rails...\r\n");
        }
    } else {
        if (current_buffered_bytes == 0) {
            g_audio_gate_open = false;
            dprintf("(HTTP)(WARN) Buffer Underrun! Re-buffering stream...\r\n");
        }
    }
    return g_audio_gate_open;
}



/* ==========================================================================
   URL Parsing Utility
   ========================================================================== */
void HttpClientStartFetch(const char *pUrl) {
    if (pUrl == NULL || strlen(pUrl) == 0) return;

    // Strict State Lock: Drop duplicate ghost commands instantly
    if (g_http_state != STATE_HTTP_IDLE && g_http_state != STATE_HTTP_ERROR) {
        return;
    }

    // Reset structural assets cleanly
    if (g_http_audio_fifo != NULL) {
        Fifo8Clear(g_http_audio_fifo);
    }
    g_audio_gate_open = false;
    g_winc_recv_pending = false;
    g_recv_data_ready = false;
    g_handshake_complete = false;
    
    // Core atomic time sync
    SetSafeWatchdogBaseline(GetSafeMillisecondCounter());

    memset(g_host_name, 0, sizeof(g_host_name));
    memset(g_file_path, 0, sizeof(g_file_path));

    const char *start = pUrl;
    if (strncmp(start, "http://", 7) == 0) start += 7;
    else if (strncmp(start, "https://", 8) == 0) start += 8;

    uint8_t i = 0;
    while (*start && *start != '/' && i < (sizeof(g_host_name) - 1)) {
        g_host_name[i++] = *start++;
    }
    g_host_name[i] = '\0';

    if (*start != '\0') {
        strncpy(g_file_path, start, sizeof(g_file_path) - 1);
    } else {
        strcpy(g_file_path, "/");
    }
    g_file_path[sizeof(g_file_path) - 1] = '\0';

    // Print the tracking diagnostics cleanly EXACTLY once
    dprintf("\r\n(HTTP) Launching pipeline for host: %s\r\n", g_host_name);
    
    g_http_state = STATE_HTTP_RESOLVE_DNS; // State 2
    gethostbyname((uint8_t *)g_host_name);
}



/* ==========================================================================
   Asynchronous Packet Processing Engine
   ========================================================================== */
// ==========================================================================
// 2. ZERO-PARSING PAYLOAD ENGINE
// ==========================================================================
static bool process_network_payload(uint8_t *pBuffer, uint16_t length) {
    if (g_http_audio_fifo == NULL || pBuffer == NULL || length == 0) return false;
    
    Fifo8_t *fifo = g_http_audio_fifo;
    
    // FIX: Use your verified native macro to read the true structural free space!
    if (HttpAudioFreeCount() < length) {
        return false;
    }
    
    // 2. Calculate available space before the array wrap-around boundary edge
    uint32_t space_to_end = fifo->FifoSize - fifo->IndexIn;
    
    if (length <= space_to_end) {
        memcpy(fifo->buffer + fifo->IndexIn, pBuffer, length);
        fifo->IndexIn = (fifo->IndexIn + length) % fifo->FifoSize;
    } else {
        memcpy(fifo->buffer + fifo->IndexIn, pBuffer, space_to_end);
        memcpy(fifo->buffer, pBuffer + space_to_end, length - space_to_end);
        fifo->IndexIn = (length - space_to_end) % fifo->FifoSize;
    }
    
    // Update counters safely in RAM
    fifo->BufFull += length;
    fifo->BufFree -= length;
    
    return true;
}

/* ==========================================================================
   Driver Core Callback Triggers
   ========================================================================== */
// Place this reference at the very top of your callback source file
extern uint32_t g_http_stream_core_ticks;
volatile bool g_tx_done = false;
volatile bool g_rx_done = false;
volatile sint16 g_cb_status = 0;

void http_client_socket_cb(SOCKET sock, uint8 u8Msg, void *pvMsg) {
    if (sock != g_web_socket) return;
    
    switch(u8Msg) {
        case SOCKET_MSG_CONNECT: {
            tstrSocketConnectMsg *pstrConnect = (tstrSocketConnectMsg *)pvMsg;
            if (pstrConnect) {
                g_cb_status = (sint16)pstrConnect->s8Error;
                g_tx_done = true; 
            }
            break;
        }

        case SOCKET_MSG_SEND: {
            g_tx_done = true; 
            break;
        }

        case SOCKET_MSG_RECV: {
            tstrSocketRecvMsg *pstrRx = (tstrSocketRecvMsg *)pvMsg;
            if (pstrRx) {
                g_cb_status = pstrRx->s16BufferSize;
                if (pstrRx->s16BufferSize > 0 && pstrRx->pu8Buffer != NULL) {
                    process_network_payload(pstrRx->pu8Buffer, pstrRx->s16BufferSize);
                    // Print out the first 4 characters of this packet as a string trace
                    char peek_buf[5] = {0};
                    int i;
                    for(i = 0; i < 4 && i < pstrRx->s16BufferSize; i++) {
                      // Replace non-printable control characters with dots so the terminal doesn't glitch
                      char c = pstrRx->pu8Buffer[i];
                      peek_buf[i] = (c >= 32 && c <= 126) ? c : '.';
                    }
                    dprintf("[CALLBACK-PEEK] Size: %d Bytes | Leading Data: [%s]\r\n", pstrRx->s16BufferSize, peek_buf);
                }
                g_rx_done = true; // Set flag to prompt main task to issue next token instantly!
            }
            break;
        }
    }
}


/* ==========================================================================
   Asynchronous State Driver Loop Engine
   ========================================================================== */

void HttpClientTask(void) {
    uint32_t current_ticks = ReadCoreTimer();
    static uint32_t g_cooldown_start_ticks = 0;
    static uint8_t last_printed_state = 0xFF;

    if (g_http_state != last_printed_state) {
        dprintf("[STATE-TRACE] Changing state: %s -> %s\r\n", 
                HttpStateString[last_printed_state], HttpStateString[g_http_state]);
        last_printed_state = g_http_state;
    }

    switch(g_http_state) {
        case STATE_HTTP_IDLE:
        case STATE_HTTP_RESOLVE_DNS:
            break;

        case STATE_HTTP_CONNECTING: {
            if (!g_tx_done) break;
            g_tx_done = false;
            
            if (g_cb_status == 0) {
                dprintf("[STATE-INFO] TCP Link Ready. Physical connection established.\r\n");
                g_http_state = STATE_HTTP_SEND_REQUEST;
            } else {
                g_http_state = STATE_HTTP_ERROR;
            }
            break;
        }

        case STATE_HTTP_SEND_REQUEST: {
            char tx_buffer[512];
            int request_len = sprintf(tx_buffer, 
                "GET %s HTTP/1.0\r\n"
                "Host: plaintext.w6iwi.org\r\n"
                "User-Agent: PIC32MZ-AudioEngine/1.0\r\n"
                "Connection: close\r\n\r\n", 
                g_file_path
            ); 
            
            g_tx_done = false;
            g_http_state = STATE_HTTP_WAIT_SEND_CONFIRM;
            send(g_web_socket, tx_buffer, request_len, 0);
            break;
        }

        case STATE_HTTP_WAIT_SEND_CONFIRM: {
            if (!g_tx_done) break;
            g_tx_done = false;
            
            // Move directly to command issuance at full hardware speed
            g_packet_wait_start_ticks = current_ticks; 
            g_http_state = STATE_HTTP_STREAM_ISSUE_RECV;
            break;
        }

        case STATE_HTTP_STREAM_ISSUE_RECV: {
            if (Fifo8Free(g_http_audio_fifo) < sizeof(g_socket_rx_buffer)) {
                break; 
            }
            
            g_rx_done = false;
            g_cb_status = 0;
            g_packet_wait_start_ticks = current_ticks; 
            
            sint16 recv_result = recv(g_web_socket, g_socket_rx_buffer, sizeof(g_socket_rx_buffer), 0);
            
            if (recv_result < 0) {
                g_cooldown_start_ticks = current_ticks;
                g_http_state = STATE_HTTP_STREAM_RECV_COOLDOWN;
            } else {
                g_http_state = STATE_HTTP_STREAM_WAIT_CALLBACK;
                
                // CRITICAL PACING FIX:
                // Force HttpClientTask to return immediately. This guarantees that 
                // the main loop gets a clean iteration to process WifiPoll() and 
                // stabilize the SPI physical hardware layers before we start monitoring the callback.
                return; 
            }
            break;
        }
        case STATE_HTTP_STREAM_WAIT_CALLBACK:
            if (g_rx_done) {
                g_rx_done = false; 
                
                if (g_cb_status > 0) {
                    // Capture the exact core timer tick when the packet finished
                    g_cooldown_start_ticks = current_ticks; 
                    g_http_state = STATE_HTTP_STREAM_RECV_COOLDOWN;
                } else if (g_cb_status == SOCK_ERR_TIMEOUT) {
                    g_http_state = STATE_HTTP_ERROR;
                }
            }
            break;
    
        case STATE_HTTP_STREAM_RECV_COOLDOWN:
        { 
            uint32_t elapsed_ms = (current_ticks - g_cooldown_start_ticks) / CORE_TIMER_TICKS_PER_MS;
            
            // Allow 30ms for the WINC1500 firmware to process over-the-air TCP ACKs 
            // and advance its sliding window before we request more data.
            if ((elapsed_ms >= 30) &&
                (Fifo8Free(g_http_audio_fifo) >= sizeof(g_socket_rx_buffer))) 
            {
                g_http_state = STATE_HTTP_STREAM_ISSUE_RECV;
            }
            break;
        }
        
        case STATE_HTTP_ERROR: {
            HttpPrintStatus();
            if (g_web_socket >= 0) {
                close(g_web_socket);
                g_web_socket = -1;
            }
            HttpAudioFifoClear(); 
            g_http_state = STATE_HTTP_IDLE;
            break;
        }
        
        default:
            break;
    }

    // =====================================================================
    // ISOLATED TIMEOUT MONITOR
    // =====================================================================
    if (g_http_state == STATE_HTTP_STREAM_WAIT_CALLBACK) {
        uint32_t elapsed_ms = (current_ticks - g_packet_wait_start_ticks) / CORE_TIMER_TICKS_PER_MS;
        if (elapsed_ms > 5000UL) {
            dprintf("[STATE-TIMEOUT] 5000ms over-the-air data lag hit.\r\n");
            g_http_state = STATE_HTTP_ERROR; 
        }
    }
}




/* ==========================================================================
   Terminal Diagnostic Status Output
   ========================================================================== */
void HttpPrintStatus(void) {
   const char *state_string = "UNKNOWN";
    
    // Read the current state atomically
    uint8_t current_state = (uint8_t)g_http_state;
    state_string="Unknown";
    if((current_state>=0)&&(current_state<STATE_HTTP_MAX)){
      state_string=HttpStateString[current_state];
    }

    // Safely extract your native FIFO counters out of raw RAM via your macros
    uint32_t bytes_used = HttpAudioFullCount();
    uint32_t bytes_free = HttpAudioFreeCount();

    // Send the telemetry payload directly out through the automated Harmony TX FIFO queue!
    dprintf("\r\n--- WINC1500 HTTP CLIENT STATUS ---\r\n");
    dprintf("Engine State       : %s (Raw State: %u)\r\n", state_string, current_state);
    dprintf("Audio Gate Rails   : %s\r\n", g_audio_gate_open ? "UNMUTED / ACTIVE" : "MUTED / BUFFERING");
    dprintf("FIFO Cache Space   : %u / 65536 Bytes Used\r\n", bytes_used);
    dprintf("FIFO Free Headroom : %u Bytes Remaining\r\n", bytes_free);
    dprintf("Target Hostname    : %s\r\n", g_host_name);
    dprintf("Streaming Target   : %s\r\n", g_file_path);
    dprintf("------------------------------------\r\n>");
}

/* ==========================================================================
   Dedicated 19.4.4 Native DNS Resolver Callback Handler
   ========================================================================== */
void http_client_dns_cb(uint8_t *pu8HostName, uint32_t u32IPAddress) {
    struct sockaddr_in socket_address;
    
    // 1. VERIFY VALID DNS DATA
    if (u32IPAddress == 0) {
        dprintf("(HTTP)(ERR) DNS Resolution failed! IP is 0.0.0.0\r\n");
        g_http_state = STATE_HTTP_ERROR;
        return;
    }

    dprintf("(CALLBACK) DNS Resolved Successfully!\r\n");
    dprintf("Target IP: %d.%d.%d.%d\r\n", 
            (uint8_t)(u32IPAddress),       (uint8_t)(u32IPAddress >> 8), 
            (uint8_t)(u32IPAddress >> 16), (uint8_t)(u32IPAddress >> 24));

    // 2. OPEN A FRESH HARDWARE SOCKET
    // The WINC1500 requires an active socket allocation before a connection is made.
    // If g_web_socket was closed or uninitialized, connectSocket would throw a -6.
    g_web_socket = socket(AF_INET, SOCK_STREAM, 0);
    if (g_web_socket < 0) {
        dprintf("(HTTP)(ERR) Failed to allocate hardware socket!\r\n");
        g_http_state = STATE_HTTP_ERROR;
        return;
    }

    // 3. CLEANLY RE-INITIALIZE THE TARGET ADDRESS BLOCK
    memset(&socket_address, 0, sizeof(struct sockaddr_in));
    socket_address.sin_family = AF_INET;
    socket_address.sin_port = _htons(80); // Standard HTTP port
    socket_address.sin_addr.s_addr = u32IPAddress;

    // 4. TRIGGER PHYSICAL SOCKET ESTABLISHMENT
    g_http_state = STATE_HTTP_CONNECTING; // Advance state tracking
    
    sint16 connect_result = connectSocket(g_web_socket, (struct sockaddr *)&socket_address, sizeof(struct sockaddr_in));
    
    if (connect_result < 0) {
        dprintf("(HTTP)(ERR) Physical socket connection request rejected! Code: %d\r\n", connect_result);
        g_http_state = STATE_HTTP_ERROR;
    } else {
        dprintf("(HTTP) Connection request handshake sent to WINC1500!\r\n");
    }
}
