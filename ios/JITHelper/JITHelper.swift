import Foundation

/// Embedded iOS 26+ TXM JIT helper extension (StikJIT / BreakpointJIT pattern from Henge & Purplish).
/// Attaches to the parent Cinnammonium process over LocalDevVPN, services `brk #0xf00d`
/// (`_cinna_ios_break_get_jit_mapping`) once to allocate the split-W^X RX JIT region, then detaches.
@objc(CinnammoniumJITHelper)
final class CinnammoniumJITHelper: NSObject {
    static let breakOpcodeAlloc: UInt64 = 1
    static let breakOpcodeDetach: UInt64 = 0
}
