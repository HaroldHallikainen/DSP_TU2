#ifndef HTTP_CLIENT_H
#define HTTP_CLIENT_H

#include <stdint.h>
#include <stdbool.h>
#include "fifo8.h"

// Expose public global pointers
extern Fifo8_t *g_http_audio_fifo;
extern bool g_audio_gate_open;


// Public tracking counters exposed via header macros
#define HttpAudioFullCount()    (g_http_audio_fifo->BufFull)
#define HttpAudioFreeCount()    (g_http_audio_fifo->BufFree)
#define HttpAudioFifoClear()    Fifo8Clear(g_http_audio_fifo)

// =============================================================================
// PUBLIC ENGINE & COMMAND PROTOTYPES (Restored for CommandInterpreter.c)
// =============================================================================
void HttpClientInit(void);
void HttpClientTask(void);
bool HttpAudioByteAvailable(void);

// Terminal Status and Auto-Loop control assets
void HttpPrintStatus(void);
void HttpSetAutoLoop(bool enable);
bool HttpGetAutoLoopState(void);
void HttpClientStartFetch(const char *url_string);


#ifndef HTTP_STATES_H
#define HTTP_STATES_H

// 1. Master list definition
#define HTTP_STATE_LIST(X) \
    X(STATE_HTTP_IDLE) \
    X(STATE_HTTP_RESOLVE_DNS) \
    X(STATE_HTTP_CONNECTING) \
    X(STATE_HTTP_SEND_REQUEST) \
    X(STATE_HTTP_WAIT_SEND_CONFIRM) \
    X(STATE_HTTP_STREAM_RX_SETTLE) \
    X(STATE_HTTP_STREAM_ISSUE_RECV) \
    X(STATE_HTTP_STREAM_WAIT_CALLBACK) \
    X(STATE_HTTP_STREAM_RECV_COOLDOWN) \
    X(STATE_HTTP_ERROR)

// 2. Generate the enum type
#define DEFINE_ENUM(state) state,
typedef enum {
    HTTP_STATE_LIST(DEFINE_ENUM)
    STATE_HTTP_MAX
} HttpState;
#undef DEFINE_ENUM

// 3. Declare the string array as extern (visible to other files)
extern const char* HttpStateString[];

#endif // HTTP_STATES_H



#define ReadCoreTimer()                 __builtin_mfc0(9, 0)
#define CORE_TIMER_TICKS_PER_MS         100000UL




// GLOBAL EXPORTED VARIABLES 
extern volatile uint8_t g_http_state; 

// =============================================================================
// GLOBAL PUBLIC INLINE EXTRACTION LAYER
// Forces the compiler to paste this raw memory tracking assembly directly 
// into your 8 kHz main loop/Timer 2 consumer context!
// =============================================================================
inline char HttpClientFifoGet(Fifo8_t *fifo) {
    char result = 0;
    if (fifo && fifo->BufFull > 0) {
        result = fifo->buffer[fifo->IndexOut];
        fifo->IndexOut = (fifo->IndexOut + 1) % fifo->FifoSize;
        fifo->BufFull--;
        fifo->BufFree++;
    }
    return result;
}

// Global public macro for your 8 kHz audio consumer code section
#define HttpAudioGetByte()      ((uint8_t)HttpClientFifoGet(g_http_audio_fifo))

#endif // HTTP_CLIENT_H
