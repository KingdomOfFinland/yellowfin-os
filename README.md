# YellowfinOS

**A small, independent, fish-themed hobby operating system.**  
And no, this is not affiliated with tunaOS. 🐟

YellowfinOS is a bare-metal operating system project written primarily in C and built for the **32-bit x86 (i686)** architecture. It is not based on Linux, Windows, or BSD.

<sub> you actually thought didn't you? 
<sub> stoopid

anyway
 ## Current release

**Version:** 0.4  
**Release date:** 24 December 2026

See the [GitHub Releases](https://github.com/KingdomOfFinland/yellowfin-os/releases) page for downloads and release notes.

## Project features

Some of the main components and areas of development:

- **Corn Kernel** — the YellowfinOS kernel.
- **Shark Loader** — bootloader and early graphics-mode setup.
- **FTFS v3** — the native Yellowfin filesystem.
- **FSH** — the Yellowfin shell.
- **Selawik** — graphical user-interface work.
- **YAS** — user and account management.
- **Graphics** — VBE framebuffer support, with a 1280×720×32 target mode and fallback modes.
- **Networking** — NE2000 networking support, including QEMU testing.
- **Hardware support** — ongoing work on storage, audio, graphics, and network drivers.

YellowfinOS is actively developed, so feature completeness and hardware compatibility vary between releases.

## Building

The project includes a Windows batch build script:

```bat
build.bat
```

The development toolchain currently uses:

- an `i686-elf-gcc` cross-compiler
- NASM
- xorriso
- QEMU (for testing)

Make sure the required tools are installed and available to the build script before building. Build output and supported options may change as development continues.

## Running

YellowfinOS is primarily tested in **QEMU**. Hardware compatibility on physical machines is still a work in progress.

## Roadmap

The long-term goal is **YellowfinOS 1.0**, currently targeted for **20 October 2027**.

Planned development includes continued work on:

- hardware and device-driver support
- storage and filesystem features
- graphics and desktop functionality
- networking
- system utilities and applications

## Project links

- [Source code](https://github.com/KingdomOfFinland/yellowfin-os)
- [Releases](https://github.com/KingdomOfFinland/yellowfin-os/releases)
- [Issues](https://github.com/KingdomOfFinland/yellowfin-os/issues)

---

*YellowfinOS is an independent hobby operating-system project by KingdomOfFinland.*
