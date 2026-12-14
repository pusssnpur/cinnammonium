# Cinnammonium

Universal Apple Emulator for iOS combining **watchOS, iOS, iPadOS, and macOS** with **JIT**.

## Architecture

Cinnammonium unifies the best architectural pieces from **Purplish**, **iDroid**, and **Henge**:

1. **Purplish-style Usermode XNU Kernel ("cut out the kernel")** (`src/kern/`):
   - Boots unmodified **watchOS** (`Watch7,1` `arm64e`, `Watch4,1` `arm64_32`, `Watch3,3` `armv7k`), **iOS** (`iPhone14,7`, `iPhone3,1`), **iPadOS** (`iPad14,1`), and lightweight **macOS** userlands inside a single iOS app process—no XNU kernel, no `fork()`/`seccomp` host Linux requirements.
   - Clean-room Mach IPC (`ipc.cpp`), profile-aware IOKit Registry (`iokit.cpp` with Apple Watch Digital Crown, Taptic Engine, Metal `IOAcceleratorES`, `AppleCLCD`), VFS overlay (`vfs.cpp`), and unified Darwin/XNU BSD + Mach syscall dispatcher (`syscalls.cpp`).
2. **64-bit Sparse Soft-MMU** (`src/mem/soft_mmu.cpp`):
   - Removes Purplish's 4 GB flat window limit to support full 96 GiB (iOS/iPadOS/watchOS) and 192 GiB (macOS) guest address spaces without exceeding iOS Jetsam limits.
   - Refcounted frame pool, Copy-on-Write `fork()`, zero-copy shared `IOSurface` mappings, and JIT code-page dirty tracking.
3. **Dual-Architecture JIT + iOS W^X Manager** (`src/jit/`):
   - Unified W^X manager (`jit_wx.cpp`) supporting iOS 26+ TXM `DualMap` (`brk #0xf00d` + `vm_remap`), A15+ `Flip`, `MAP_JIT`, and Linux RWX for CI testing.
   - `Arm64Jit` (`arm64` / `arm64e` / `arm64_32`) + `Arm32Jit` (`armv7` / `armv7k`).
4. **Full-System macOS VM & Direct Metal Bridge** (`src/vm/macos_vm.cpp`, `src/gfx/metal_bridge.mm`):
   - Coordinates Henge's `vmapple` full-system VM for full macOS guests and presents guest `IOSurface` / Metal streams directly to host `CAMetalLayer`.

## Building & Testing (Linux / macOS)

```bash
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/cinnammonium --list-profiles
```

## Building for iOS (macOS + Xcode)

```bash
cmake -B build-ios -G Ninja -DCINNAMONIUM_IOS_TARGET=ON -DCMAKE_SYSTEM_NAME=iOS
cmake --build build-ios
cd ios && xcodegen generate
open Cinnammonium.xcodeproj
```
