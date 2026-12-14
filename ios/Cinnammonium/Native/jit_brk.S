/* AArch64 BreakpointJIT RPC stubs for iOS 26+ TXM (StikDebug / CinnammoniumJITHelper).
 * Calling convention: x0 = addr (NULL), x1 = size, x16 = opcode (1 = alloc RX, 0 = detach).
 * Debugger intercepts `brk #0xf00d`, allocates RX pages, touches every 16 KB page, and
 * returns the RX address in x0. */

#if defined(__aarch64__)
.text
.align 2

.globl _cinna_ios_break_get_jit_mapping
_cinna_ios_break_get_jit_mapping:
    mov     x16, #1
    brk     #0xf00d
    ret

.globl _cinna_ios_break_jit_detach
_cinna_ios_break_jit_detach:
    mov     x16, #0
    brk     #0xf00d
    ret
#endif
