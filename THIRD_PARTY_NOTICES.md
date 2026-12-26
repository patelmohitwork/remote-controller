# Third-Party Notices

## OpenSSL

The Lite Windows release calls Windows CNG (bcrypt.dll) for ECDH P-256, HMAC-SHA256 HKDF, AES-256-GCM, SHA-256 and secure random generation. OpenSSL is not linked or bundled in this release; the optional portable source backend may use OpenSSL 3.x.

OpenSSL is distributed under the Apache License 2.0. See the OpenSSL project for the complete license text and notices:

https://www.openssl.org/source/license.html

## stb_image and stb_image_write

The project includes `stb_image.h` and `stb_image_write.h` in `third_party/stb/`.

These single-header libraries are from Sean Barrett's stb project and are distributed under their permissive public-domain-like license. Review the license text at the top of each header before redistribution.

## OpenH264 (optional)

OpenH264 is copyright Cisco Systems, Inc. and distributed under a BSD license.
See https://github.com/cisco/openh264 for source and its license. The Windows test
zip includes a third-party MSYS2 static build and its license, not Cisco's
separately distributed binary. Review relevant patent terms before redistribution.
