/*******************************************************************************
  MPLAB Harmony Exceptions Source File

  File Name:
    exceptions.c

  Summary:
    This file contains a function which overrides the default _weak_ exception
    handler provided by the XC32 compiler.

  Description:
    This file redefines the default _weak_  exception handler with a more debug
    friendly one. If an unexpected exception occurs the code will stop in a
    while(1) loop.  The debugger can be halted and two variables _excep_code and
    _except_addr can be examined to determine the cause and address where the
    exception occurred.
 *******************************************************************************/

// DOM-IGNORE-BEGIN
/*******************************************************************************
* Copyright (C) 2018 Microchip Technology Inc. and its subsidiaries.
*
* Subject to your compliance with these terms, you may use Microchip software
* and any derivatives exclusively with Microchip products. It is your
* responsibility to comply with third party license terms applicable to your
* use of third party software (including open source software) that may
* accompany Microchip software.
*
* THIS SOFTWARE IS SUPPLIED BY MICROCHIP "AS IS". NO WARRANTIES, WHETHER
* EXPRESS, IMPLIED OR STATUTORY, APPLY TO THIS SOFTWARE, INCLUDING ANY IMPLIED
* WARRANTIES OF NON-INFRINGEMENT, MERCHANTABILITY, AND FITNESS FOR A
* PARTICULAR PURPOSE.
*
* IN NO EVENT WILL MICROCHIP BE LIABLE FOR ANY INDIRECT, SPECIAL, PUNITIVE,
* INCIDENTAL OR CONSEQUENTIAL LOSS, DAMAGE, COST OR EXPENSE OF ANY KIND
* WHATSOEVER RELATED TO THE SOFTWARE, HOWEVER CAUSED, EVEN IF MICROCHIP HAS
* BEEN ADVISED OF THE POSSIBILITY OR THE DAMAGES ARE FORESEEABLE. TO THE
* FULLEST EXTENT ALLOWED BY LAW, MICROCHIP'S TOTAL LIABILITY ON ALL CLAIMS IN
* ANY WAY RELATED TO THIS SOFTWARE WILL NOT EXCEED THE AMOUNT OF FEES, IF ANY,
* THAT YOU HAVE PAID DIRECTLY TO MICROCHIP FOR THIS SOFTWARE.
*******************************************************************************/
// DOM-IGNORE-END

// *****************************************************************************
// *****************************************************************************
// Section: Included Files
// *****************************************************************************
// *****************************************************************************
#include "device.h"
#include "definitions.h"
#include <stdio.h>
#include <xc.h>
#include <stdint.h>
#include "main.h"// definition of dprintf



// *****************************************************************************
// *****************************************************************************
// Section: Global Data Definitions
// *****************************************************************************
// *****************************************************************************

/*******************************************************************************
  Exception Reason Data

  <editor-fold defaultstate="expanded" desc="Exception Reason Data">

  Remarks:
    These global static items are used instead of local variables in the
    _general_exception_handler function because the stack may not be available
    if an exception has occured.
*/

/* Address of instruction that caused the exception. */
static unsigned int _excep_addr;

/* Enum identifying the cause */
typedef enum {
    EXCEP_IRQ      =  0, // interrupt
    EXCEP_AdEL     =  4, // address error exception (load or ifetch)
    EXCEP_AdES     =  5, // address error exception (store)
    EXCEP_IBE      =  6, // bus error (ifetch)
    EXCEP_DBE      =  7, // bus error (load/store)
    EXCEP_Sys      =  8, // syscall
    EXCEP_Bp       =  9, // breakpoint
    EXCEP_RI       = 10, // reserved instruction
    EXCEP_CpU      = 11, // coprocessor unusable
    EXCEP_Overflow = 12, // arithmetic overflow
    EXCEP_Trap     = 13, // trap (possible divide by zero)
    EXCEP_IS1      = 16, // implementation specfic 1
    EXCEP_CEU      = 17, // CorExtend Unuseable
    EXCEP_C2E      = 18, // coprocessor 2
} excep_code;

/* Code identifying the cause of the exception (CP0 Cause register). */
static excep_code _excep_code;

// </editor-fold>

/*******************************************************************************
  Function:
    void _general_exception_handler ( void )

  Description:
    A general exception is any non-interrupt exception which occurs during program
    execution outside of bootstrap code.

  Remarks:
    Refer to the XC32 User's Guide for additional information.
 */


#if 0 // Old exception handler
void __attribute__((noreturn)) _general_exception_handler ( void )
{
    /* Mask off the ExcCode Field from the Cause Register
    Refer to the MIPs Software User's manual */
    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();

    while (1)
    {
        #if defined(__DEBUG) || defined(__DEBUG_D) && defined(__XC32)
            __builtin_software_breakpoint();
        #endif
    }
}
#endif // old exception handler


// Array to translate raw Cause codes to human-readable text strings
static const char *exception_reasons[] = {
    "Interrupt", "TLB Modified", "TLB Miss (Load/Fetch)", "TLB Miss (Store)",
    "Address Error (Load/Fetch)", "Address Error (Store)", "Bus Error (Instruction Fetch)", "Bus Error (Data Load/Store)",
    "Syscall", "Breakpoint", "Reserved Instruction", "Coprocessor Unusable",
    "Arithmetic Overflow", "Trap", "MSA Floating Point", "Implementation Specific",
    "CorExtend Unusable", "Coprocessor 2 Exception", "Reserved (18)", "Reserved (19)",
    "TLB Execute Inhibit", "Reserved (21)", "Reserved (22)", "WATCH Exception",
    "Machine Check", "Reserved (25)", "Reserved (26)", "Reserved (27)",
    "Reserved (28)", "Reserved (29)", "Cache Error", "Reserved (31)"
};

void _general_exception_handler(void)
{
    // 1. Read CP0 Cause and EPC registers instantly
    uint32_t _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    uint32_t _excep_addr = _CP0_GET_EPC();
    
    // 2. Shut down interrupts immediately to prevent cascade crashes
    __builtin_disable_interrupts();
    
    // 3. Print the text layout directly to your active serial interface
    dprintf("\r\n!!! CRITICAL HARDWARE EXCEPTION !!!\r\n");
    if (_excep_code < 32) {
        dprintf("CAUSE: %s (Code: %u)\r\n", exception_reasons[_excep_code], _excep_code);
    } else {
        dprintf("CAUSE: Unknown Exception (%u)\r\n", _excep_code);
    }
    dprintf("ADDRESS (EPC): 0x%08X\r\n", _excep_addr);
    
    // 4. Force flash the buffers and enter a dead loop for debugger connection
    while (1) {
        Nop();
    }
}


/*******************************************************************************
  Function:
    void _bootstrap_exception_handler ( void )

  Description:
    A bootstrap exception is any exception which occurs while bootstrap code is
    running (STATUS.BEV bit is 1).

  Remarks:
    Refer to the XC32 User's Guide for additional information.
 */

#if 0 // original code
void __attribute__((noreturn)) _bootstrap_exception_handler(void)
{
    /* Mask off the ExcCode Field from the Cause Register
    Refer to the MIPs Software User's manual */
    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();

    while (1)
    {
        #if defined(__DEBUG) || defined(__DEBUG_D) && defined(__XC32)
            __builtin_software_breakpoint();
        #endif
    }
}

#endif

void __attribute__((noreturn)) _bootstrap_exception_handler(void)
{
    static volatile uint32_t _excep_code;
    static volatile uint32_t _excep_addr;
    static volatile uint32_t _bad_vaddr;
    static char excep_buf[128];

    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();
    _bad_vaddr  = _CP0_GET_BADVADDR();

    sprintf(excep_buf,
            "\r\n*** BOOTSTRAP EXCEPTION ***\r\n"
            "Cause: 0x%02X | EPC: 0x%08X | BadVA: 0x%08X\r\n",
            (unsigned int)_excep_code,
            (unsigned int)_excep_addr,
            (unsigned int)_bad_vaddr);
    PrintString(excep_buf);

    while (1)
    {
        WDT_Clear();
        #if defined(__DEBUG) || (defined(__DEBUG_D) && defined(__XC32))
            __builtin_software_breakpoint();
        #endif
    }
}


#if 0
void __attribute__((nomips16)) _general_exception_handler(void)
{
    static volatile uint32_t _excep_code;
    static volatile uint32_t _excep_addr;
    static volatile uint32_t _bad_vaddr;
    static char excep_buf[160];
    const char *cause_str;

    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();
    _bad_vaddr  = _CP0_GET_BADVADDR();

    switch (_excep_code)
    {
        case 0x00: cause_str = "Interrupt"; break;
        case 0x04: cause_str = "AdEL (Address error - load/ifetch)"; break;
        case 0x05: cause_str = "AdES (Address error - store)"; break;
        case 0x06: cause_str = "IBE (Bus error - instruction fetch)"; break;
        case 0x07: cause_str = "DBE (Bus error - data load/store)"; break;
        case 0x08: cause_str = "Syscall"; break;
        case 0x09: cause_str = "Breakpoint"; break;
        case 0x0A: cause_str = "RI (Reserved instruction)"; break;
        case 0x0B: cause_str = "CpU (Coprocessor unusable)"; break;
        case 0x0C: cause_str = "Ov (Arithmetic overflow)"; break;
        case 0x0D: cause_str = "Tr (Trap)"; break;
        case 0x17: cause_str = "WATCH (Watchpoint)"; break;
        case 0x1A: cause_str = "DSPDis (DSP ASE disabled)"; break;
        default:   cause_str = "Unknown exception"; break;
    }

    sprintf(excep_buf,
            "\r\n*** GENERAL EXCEPTION ***\r\n"
            "Cause: 0x%02X - %s\r\n"
            "EPC  : 0x%08X\r\n"
            "BadVA: 0x%08X\r\n",
            (unsigned int)_excep_code, cause_str,
            (unsigned int)_excep_addr, (unsigned int)_bad_vaddr);

    PrintString(excep_buf);

    while (1)
    {
        WDT_Clear();
        Nop();
    }
}
#endif

/*******************************************************************************
  Function:
    void _cache_err_exception_handler ( void )

  Description:
    A cache-error exception occurs when an instruction or data reference detects
    a cache tag or data error. This exception is not maskable. To avoid
    disturbing the error in the cache array the exception vector is to an
    unmapped, uncached address. This exception is precise.

  Remarks:
    Refer to the XC32 User's Guide for additional information.
 */

void __attribute__((noreturn)) _cache_err_exception_handler(void)
{
    /* Mask off the ExcCode Field from the Cause Register
    Refer to the MIPs Software User's manual */
    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();

    while (1)
    {
        #if defined(__DEBUG) || defined(__DEBUG_D) && defined(__XC32)
            __builtin_software_breakpoint();
        #endif
    }
}

/*******************************************************************************
  Function:
    void _simple_tlb_refill_exception_handler ( void )

  Description:
    During an instruction fetch or data access, a TLB refill exception occurs
    when no TLB entry matches a reference to a mapped address space and the EXL
    bit is 0 in the Status register. Note that this is distinct from the case
    in which an entry matches, but has the valid bit off. In that case, a TLB
    Invalid exception occurs.

  Remarks:
    Refer to the XC32 User's Guide for additional information.
 */

void __attribute__((noreturn)) _simple_tlb_refill_exception_handler(void)
{
    /* Mask off the ExcCode Field from the Cause Register
    Refer to the MIPs Software User's manual */
    _excep_code = (_CP0_GET_CAUSE() & 0x0000007C) >> 2;
    _excep_addr = _CP0_GET_EPC();

    while (1)
    {
        #if defined(__DEBUG) || defined(__DEBUG_D) && defined(__XC32)
            __builtin_software_breakpoint();
        #endif
    }
}
/*******************************************************************************
 End of File
*/
