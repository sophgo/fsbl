# FSBL

FSBL is First Stage Boot Loader.
Act as ATF BL2.

# License

- Project license: GPL-2.0-or-later (SPDX: GPL-2.0-or-later). Unless stated otherwise at file level, original code authored by Sophgo Technologies in this repository is licensed under GPL-2.0-or-later (see LICENSE at repository root).

- This project contains code derived from U-Boot (SPDX: GPL-2.0+) which is compiled into the FSBL image (see lib/cli_simple/ below). The project as a whole is therefore distributed under the GPL; BSD licensing is not applicable.

- Upstream attributions and Third-party licenses:

    - Portions derived from ARM Trusted Firmware and related sources
        Copyright (c) 2013-2017, ARM Limited and Contributors
        License: BSD-3-Clause

    - Additional components from Arm Limited
        2012-2020: MIT-licensed files (SPDX: MIT)
        2006-2015: Apache-2.0-licensed files (SPDX: Apache-2.0)

    - .clang-format
        SPDX: GPL-2.0

    - lib/cli_simple/; include/lib/cli.h; include/drivers/usb/
        SPDX: GPL-2.0+

    - include/lib/libfdt/
        License: dual BSD-2-Clause OR GPL-2.0-or-later

    - lib/crc/crc16.c
        SPDX: eCos-2.0

    - lib/libtommath/
        SPDX: Unlicense

    - lib/libtomcrypt/
        License: public domain

    - lib/BigDigits/
        License: MPL-2.0 (see lib/BigDigits/LICENSE.txt)

    - lib/lz4/
        License: BSD-2-Clause

    - lib/lzma/
        License: public domain

    - third_party/mbedtls-mbedtls-2.12.0/
        SPDX: Apache-2.0; upstream mbedTLS 2.x is dual-licensed
        Apache-2.0 OR GPL-2.0-or-later, so the GPL side applies when
        linked into this GPL-2.0-or-later project

    - third_party/tinyscheme/
        License: BSD-3-Clause

- Compliance notes

    - File-level SPDX headers are authoritative for each file's license.
    - Source distributions: keep this repository's LICENSE, the third-party license texts, and all file headers.
    - Redistribution of binaries built from this source must comply with the GPL: provide the corresponding source and license texts for any GPL-licensed components you distribute or link.
    - No upstream Apache NOTICE content is required in this tree per current inventory.
