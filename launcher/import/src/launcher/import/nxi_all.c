/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_all.c: the whole import engine as one translation unit. A build adds this one file (the launchers, their tests, the Android launcher
 * library); the LZMA decoder itself comes from launcher/vendor/nimbus_codecs.c, which those builds already carry. */
#include "nxi_crc32.c"
#include "nxi_inflate.c"
#include "nxi_zip.c"
#include "nxi_7z.c"
