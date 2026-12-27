# Third-party dependencies and credits

Everything silver imports from outside this repository, with where it comes from,
who made it and the license it is used under. The `import` lines in each module
name the exact commit or version; this file is the human ledger of the same set.
Keep it in step with the imports.

## Libraries (git imports, built from source at the pinned commit)

| dependency | pinned | used by | source | license | authors |
|---|---|---|---|---|---|
| libogg | 1.3.5 | spectra (ogg_load) | https://xiph.org/ogg | BSD-3-Clause | Xiph.Org Foundation |
| libvorbis | 1.3.7 | spectra (ogg_load) | https://xiph.org/vorbis | BSD-3-Clause | Xiph.Org Foundation |
| FreeType | VER-2-13-3 | trinity | https://github.com/freetype/freetype | FreeType License (FTL); GPL-2.0 alternative | David Turner, Robert Wilhelm, Werner Lemberg and the FreeType project |
| FriBidi | v1.0.16 | features | https://github.com/fribidi/fribidi | LGPL-2.1-or-later | Behdad Esfahbod, Dov Grobgeld, Roozbeh Pournader |
| FAAC | 3aa4c6d | trinity (recording's AAC track, shared library) | https://github.com/knik0/faac | LGPL-2.1-or-later | M. Bakker, Krzysztof Nikiel and the FAAC contributors |
| libpng | 3061454d980de7d53608f594194cfac722721d2a | img | https://github.com/glennrp/libpng | PNG Reference Library License v2 | Glenn Randers-Pehrson, Cosmin Truta and contributors |
| libtiff | v4.7.2 | img | https://gitlab.com/libtiff/libtiff | libtiff License (BSD-style) | Sam Leffler, Silicon Graphics, Inc. and contributors |
| zlib | 51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf | img, features | https://github.com/madler/zlib | zlib License | Jean-loup Gailly, Mark Adler |
| Vulkan-Headers | 29184b98984f6169a5e83e97557a77cff1e5b0ca | trinity, wintest | https://github.com/KhronosGroup/Vulkan-Headers | Apache-2.0 OR MIT | The Khronos Group |
| Vulkan-Loader | e042a3a | trinity | https://github.com/KhronosGroup/Vulkan-Loader | Apache-2.0 | The Khronos Group, LunarG |
| Vulkan-Utility-Libraries | vulkan-sdk-1.4.341.0 | trinity | https://github.com/KhronosGroup/Vulkan-Utility-Libraries | Apache-2.0 | The Khronos Group, LunarG |
| Vulkan-Tools | 734638e | trinity | https://github.com/KhronosGroup/Vulkan-Tools | Apache-2.0 | The Khronos Group, LunarG |
| Vulkan-ValidationLayers | vulkan-sdk-1.4.341.0 | trinity | https://github.com/KhronosGroup/Vulkan-ValidationLayers | Apache-2.0 | The Khronos Group, LunarG |
| SPIRV-Headers | vulkan-sdk-1.4.341.0 | trinity | https://github.com/KhronosGroup/SPIRV-Headers | MIT | The Khronos Group |
| SPIRV-Tools | vulkan-sdk-1.4.341.0 | trinity | https://github.com/KhronosGroup/SPIRV-Tools | Apache-2.0 | The Khronos Group, Google |
| glslang | 715c8500e7cd67f2eba9e60e98852a1ed49d2f15 | trinity | https://github.com/KhronosGroup/glslang | BSD-3-Clause with Apache-2.0 and MIT parts (see its LICENSE.txt) | The Khronos Group, Google, LunarG, John Kessenich |
| MoltenVK | db445ff | trinity (macOS) | https://github.com/KhronosGroup/MoltenVK | Apache-2.0 | The Brenwill Workshop, The Khronos Group |
| OpenSubdiv | v3_7_0 | trinity | https://github.com/PixarAnimationStudios/OpenSubdiv | Apache-2.0 (Pixar modified) | Pixar Animation Studios |
| RNNoise | 0.2 | trinity (recording mic) | https://github.com/xiph/rnnoise | BSD-3-Clause | Xiph.Org Foundation, Mozilla, Jean-Marc Valin |
| sherpa-onnx | v1.13.4 | speech | https://github.com/k2-fsa/sherpa-onnx | Apache-2.0 | Next-gen Kaldi (k2-fsa) |
| FAAD2 | 2.11.2 | spectra (also used by speech) | https://github.com/knik0/faad2 | GPL-2.0-or-later (commercial license available) | Nero AG, Fabian Greffrath, Krzysztof Nikiel and contributors |
| Mbed TLS | ec4044008d2d069da38288bc76b0fee34ec78646 | tls | https://github.com/Mbed-TLS/mbedtls | Apache-2.0 OR GPL-2.0-or-later | Arm Limited and contributors |
| Mesa | 26.2.2 | os-bootstrap (Vulkan: venus, radv for AMD, anv for Intel; patched: os-bootstrap/mesa.diff) | https://gitlab.freedesktop.org/mesa/mesa | MIT (with other permissive parts) | The Mesa 3D project |
| libdrm | 2.4.134 | os-bootstrap (radv and anv need 2.4.133+), featured/wine | https://dri.freedesktop.org/libdrm/libdrm-2.4.134.tar.xz | MIT | The DRI project |
| libusb | 1.0.27 | fastboot (a phone's bootloader over USB) | https://github.com/libusb/libusb/releases/download/v1.0.27/libusb-1.0.27.tar.bz2 | LGPL-2.1-or-later | the libusb project (Peter Stuge, Nathan Hjelm and contributors) |
| milos-mainline Linux | v7.2.0-milos | os-bootstrap (the Fairphone 6's kernel, built) | https://github.com/milos-mainline/linux | GPL-2.0-only | Linus Torvalds and the kernel's contributors; Milos (SM7635) work by Luca Weiss and contributors |
| Raspberry Pi Linux | rpi-6.18.y (its newest commit at the build) | os-bootstrap (the Raspberry Pi 5's kernel and device trees, built) | https://github.com/raspberrypi/linux | GPL-2.0-only | Linus Torvalds and the kernel's contributors; Raspberry Pi Ltd |
| usbboot (rpiboot and mass-storage-gadget64) | master (its newest commit at the build) | os-bootstrap (writes a Pi 5's SD card over USB-C; run on the PC, not shipped) | https://github.com/raspberrypi/usbboot | Apache-2.0; boot firmware under its LICENSE.firmware (Broadcom) | Raspberry Pi Ltd |
| firmware-nonfree (Raspberry Pi's; the Pi 5's Wi-Fi: brcm/brcmfmac43455-sdio.*, cypress/cyfmac43455-sdio.*) | trixie (its newest commit at the build) | os-bootstrap (on the Pi 5's card, usr/lib/firmware) | https://github.com/RPi-Distro/firmware-nonfree | proprietary, redistributable (Cypress / Infineon firmware licence, in the repository) | Cypress Semiconductor / Infineon; packaged by Raspberry Pi Ltd |
| postmarketOS pmaports (Fairphone 6 kernel config, deviceinfo, modules-initfs, kernel-cmdline.conf; read at build time) | main | os-bootstrap (how the Fairphone 6 kernel is configured and booted) | https://gitlab.postmarketos.org/postmarketOS/pmaports | MIT (packaging); the kernel config is part of the GPL-2.0-only kernel | the postmarketOS contributors (Luca Weiss, maintainer) |
| FP6-firmware (Fairphone 6 firmware blobs) | cb1e77c | os-bootstrap (placed in the phone's boot image: GPU, audio, compute DSP, IPA, modem, video, Wi-Fi, Bluetooth) | https://github.com/FairBlobs/FP6-firmware | proprietary (Qualcomm / Fairphone; redistributed as postmarketOS does) | Qualcomm Technologies, Fairphone |
| pil-squasher | 3c9f8b8 | os-bootstrap (build tool: joins split .mdt/.bNN firmware into .mbn) | https://github.com/linux-msm/pil-squasher | BSD-3-Clause | Linaro, Bjorn Andersson and contributors |
| linux-firmware ath11k WCN6750 board-2.bin | main | os-bootstrap (the Fairphone 6's Wi-Fi board file) | https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git | Qualcomm redistributable (linux-firmware's LICENSE.QualcommAtheros_ath10k) | Qualcomm Atheros |
| mkbootimg | main | os-bootstrap (build tool: the phone's Android boot image) | https://android.googlesource.com/platform/system/tools/mkbootimg | Apache-2.0 | The Android Open Source Project |
| BusyBox (Alpine busybox-static, aarch64) | 1.37.0-r20 | os-bootstrap (pid 1 and the shell on the Fairphone 6's root until orbiter runs on arm64) | https://dl-cdn.alpinelinux.org/alpine/v3.22/main/aarch64/busybox-static-1.37.0-r20.apk | GPL-2.0-only | Erik Andersen, Rob Landley, Denys Vlasenko and the BusyBox contributors; packaged by Alpine Linux |
| iwd (with its ell) | 3.12 | wifi; runs on orbiter-os, started by init | https://mirrors.edge.kernel.org/pub/linux/network/wireless/iwd-3.12.tar.xz | LGPL-2.1-or-later | Intel Corporation and contributors |
| SPIRV-LLVM-Translator | 8e82970 | os-bootstrap (build tool: anv's built-in GPU programs) | https://github.com/KhronosGroup/SPIRV-LLVM-Translator | Apache-2.0 WITH LLVM-exception | The Khronos Group |
| libclc (from LLVM bd7db75) | bd7db75 | os-bootstrap (build tool: anv's built-in GPU programs) | https://github.com/llvm/llvm-project/tree/main/libclc | Apache-2.0 WITH LLVM-exception | The LLVM project |
| libuev | v2.4.1 | features | https://github.com/troglobit/libuev | MIT | Flemming Madsen, Joachim Wiberg |

## System libraries (linked from the OS, not fetched)

| dependency | used by | source | license | authors |
|---|---|---|---|---|
| Barlow Condensed (Regular, Bold, SemiBold, Thin, MediumItalic) | trinity/fonts (BarlowCondensed-*.ttf) | https://github.com/jpt/barlow | OFL-1.1 | Jeremy Tribby |
| Fontconfig | trinity (FontMatch, linux) | https://gitlab.freedesktop.org/fontconfig/fontconfig | MIT-style (HPND, see its COPYING) | Keith Packard and the Fontconfig contributors |

## Files fetched by url

| file | used by | source | license | authors |
|---|---|---|---|---|
| Unicode Character Database 15.0.0 (canonical decompositions, combining classes, composition exclusions; tables in src/nfc.h, made by support/nfc_table.py) | Au (au_nfc: silver reads every name in NFC) | https://www.unicode.org/ucd/ (through Python 3.12's unicodedata) | Unicode License v3 | Unicode, Inc. |
| JMdict (Japanese words, readings, word classes, frequency marks) | keyboard (Tables.ag ja_table: install/share/keyboard/ja.txt with conjugated forms) | http://ftp.edrdg.org/pub/Nihongo/JMdict_e.gz | CC BY-SA 4.0 (EDRDG licence) | the Electronic Dictionary Research and Development Group, Jim Breen and contributors |
| Tanaka corpus word indices (Japanese sentences as JMdict words, as written) | keyboard (ja_table: how often each word is used and written, which word follows which) | https://downloads.tatoeba.org/exports/jpn_indices.tar.bz2 | CC BY 2.0 FR (Tatoeba); the corpus public domain (Yasuhito Tanaka) | Yasuhito Tanaka; Jim Breen; Tatoeba contributors |
| CC-CEDICT (Chinese words, simplified and traditional, pinyin) | keyboard (Tables.ag zh_table: install/share/keyboard/zh.txt) | https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.txt.gz | CC BY-SA 4.0 | MDBG; Paul Andrew Denisowski (CEDICT) and contributors |
| Tatoeba Mandarin sentences | keyboard (zh_table: words' counts and pairs) | https://downloads.tatoeba.org/exports/per_language/cmn/cmn_sentences.tsv.bz2 | CC BY 2.0 FR | Tatoeba contributors |
| Tatoeba English sentences | keyboard (Tables.ag en_table: install/share/keyboard/en.txt, words' counts for swiping) | https://downloads.tatoeba.org/exports/per_language/eng/eng_sentences.tsv.bz2 | CC BY 2.0 FR | Tatoeba contributors |
| Unihan Readings, kHanyuPinlu (characters' counts by reading, from 现代汉语频率词典) | keyboard (zh_table: single characters' priors) | https://www.unicode.org/Public/UCD/latest/ucd/Unihan.zip | Unicode License v3 | Unicode, Inc. |
| Unicode emoji-test.txt (the emoji and their order) | keyboard (Tables.ag emoji_table: install/share/keyboard/emoji.txt) | https://unicode.org/Public/emoji/latest/emoji-test.txt | Unicode License v3 | Unicode, Inc. |
| Linux kernel source (6.18, 6.12: the build page's choices) | os-bootstrap (fetched by its build page) | https://cdn.kernel.org/pub/linux/kernel/v6.x/ | GPL-2.0-only WITH Linux-syscall-note | Linus Torvalds and the kernel community |
| Kernel configuration (os-bootstrap/linux.config, begun from Ubuntu's 6.17 config) | os-bootstrap | /boot/config-6.17.0-40-generic (Ubuntu 24.04) | GPL-2.0-only (part of the kernel build) | Canonical and the Ubuntu kernel team |
| NVIDIA open GPU kernel modules 610.57.04 | os-bootstrap (fetched by its build page) | https://github.com/NVIDIA/open-gpu-kernel-modules | MIT OR GPL-2.0-only | NVIDIA Corporation |
| NVIDIA Linux driver user-space (.run installer) 610.57.04, 615.71.09 | os-bootstrap (the drive tree's libraries, json files, gsp firmware) | https://download.nvidia.com/XFree86/Linux-x86_64/ | NVIDIA Software License (proprietary, redistribution as its terms allow) | NVIDIA Corporation |
| Linux firmware (the build host's /lib/firmware, copied into the drive tree) | os-bootstrap | https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git | per file (see its WHENCE) | the hardware vendors, gathered by the linux-firmware project |
| mtools 4.0.48 (build tool) | os-bootstrap (the installer stick's EFI partition) | https://ftp.gnu.org/gnu/mtools/mtools-4.0.48.tar.gz | GPL-3.0-or-later | Alain Knaff, David Niemi and contributors |
| EfiFs NTFS driver (ntfs_x64.efi) v1.13 | os-bootstrap (the boot program reads the kernel from an orbiter-os folder on a Windows partition) | https://github.com/pbatard/EfiFs/releases/download/v1.13/ntfs_x64.efi (sha256 202aeb2cc078693e9c03f3c0a64e8c6c44f2c75eded8a32ada5e1589753b3317) | GPL-3.0-or-later (built on GRUB's file system code) | Pete Batard and the GRUB contributors |
| Material Symbols: Wi-Fi bars, lock, off, power, restart (white fill added) | trinity/images (wifi_*, power, restart) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: mouse, keyboard, desktop_windows as display (white fill added) | trinity/images (mouse, keyboard, display) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: widgets (white fill added) | trinity/images (widgets) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: battery_full as battery (white fill added) | trinity/images (battery) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: light_mode (white fill added) | trinity/images (light_mode) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: keep as the documents pin (white fill added) | orbiter/images (keep) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: bluetooth, bluetooth_connected, bluetooth_disabled, bluetooth_searching (white fill added) | trinity/images (bluetooth*) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: apps, list, grid_view (white fill added) | orbiter/images (apps_grid, view_list, grid_view) | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: clear_all (white fill added) | orbiter/images/clear_all.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: delete_sweep (white fill added) | orbiter/images/delete_sweep.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: find_replace (white fill added) | orbiter/images/find_replace.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: edit (white fill added) | orbiter/images/edit.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: eject (white fill added) | orbiter/images/eject.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: person (white fill added) | orbiter/images/person.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: manage_search (white fill added) | orbiter/images/find_in_files.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Material Symbols: volume_up, volume_off (white fill added) | trinity/images/volume_up.svg, volume_off.svg | https://github.com/google/material-design-icons | Apache-2.0 | Google |
| Kokoro English TTS model (kokoro-en-v0_19) | speech | https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/kokoro-en-v0_19.tar.bz2 | Apache-2.0 | hexgrad (Kokoro-82M), packaged by k2-fsa |
| silver LICENSE | features (an import test) | https://raw.githubusercontent.com/ar-visions/silver/master/LICENSE | this repository's own | ar-visions |

## Notes on the copyleft entries

Spectra links FAAD2 for AAC playback. Speech imports Spectra.
[FAAD2's license](https://github.com/knik0/faad2/blob/2.11.2/README)
is GPL-2.0-or-later. Nero also describes separate commercial licensing.
When distributing FAAD2 binaries under GPLv2, follow the source
distribution terms in [section 3](https://spdx.org/licenses/GPL-2.0-or-later.html).
Review the scope of the combined program separately.

Mbed TLS and Vulkan-Headers are dual licensed and are used under Apache-2.0.
