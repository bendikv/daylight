/* Made by tools/release.py fixtures: releases signed with a key made for the
   tests and thrown away. Not for editing. */
#pragma once
#include <stdint.h>

enum { NU_FIXTURE_SIZE = 70000 };
/* The image the releases name: byte i is (i * 7 + 3) & 255, then a firmware
   header written over it by nu_fixture_image(). */
static const uint8_t nu_fixture_key[65] = {
    0x04, 0x78, 0x77, 0x6c, 0x99, 0xd9, 0xf6, 0x89, 0xe1, 0xf8, 0xa3, 0xe0, 0xa9,
    0x6a, 0xf5, 0x08, 0x5f, 0x8d, 0xf9, 0x3d, 0x40, 0xc1, 0xcf, 0x70, 0x6d, 0x54,
    0xec, 0x2f, 0xc8, 0x17, 0xd8, 0x40, 0xf5, 0x4e, 0xe2, 0xf6, 0xe5, 0xa7, 0x9d,
    0x45, 0xbc, 0x6d, 0x39, 0x4a, 0x87, 0x91, 0xbb, 0x67, 0x54, 0x5b, 0xf3, 0x6b,
    0xcc, 0xcc, 0xbd, 0xa5, 0x51, 0x1b, 0xd1, 0x6d, 0xad, 0xf2, 0x6f, 0x2e, 0x0a
};
static const char NU_FIXTURE_NEW[] =
    "daylight-update 1\n"
    "version 0.9.1\n"
    "build a1b2c3d4\n"
    "serial 1800000000\n"
    "size 70000\n"
    "sha256 c0b7046e6f359e690857db887e60060096484bd28b90d810d9037f3e598245c7\n"
    "image daylight-app.bin\n"
    "signature 304502206da05bec96d6f4fa731ce0b64f75b539759856a655b042a1efc997fe0f1b53470221008ab062805814f4978582ddbfd28a57df3ddedb360fadb7d6a40bcec180e82bfd\n";
static const char NU_FIXTURE_OLD[] =
    "daylight-update 1\n"
    "version 0.8.9\n"
    "build 0ddba11f\n"
    "serial 1700000000\n"
    "size 70000\n"
    "sha256 7eb8192f62a88a0d2c62072a5a1603fda184261e9d4c960ee75bb4f6440b1ea2\n"
    "image daylight-app.bin\n"
    "signature 30450221008afea3a05f35a0e1ca53897ebf153d383d4beb696fa4312906664c197997aac2022062d064b3e6a98fb441db1d43d726105c9a9da3d0a31f1ec2253a66ad46650892\n";
static const char NU_FIXTURE_ELSEWHERE[] =
    "daylight-update 1\n"
    "version 0.9.1\n"
    "build a1b2c3d4\n"
    "serial 1800000001\n"
    "size 70000\n"
    "sha256 c0b7046e6f359e690857db887e60060096484bd28b90d810d9037f3e598245c7\n"
    "image https://files.example.net/fw/daylight-app.bin\n"
    "signature 3045022100db61f777352e9e1941574dc7f9a1bf05866a557f8aa2cfc63dc1a0286a96819802203e597628fbcdf348fa45920b162ea8882c4fd89b783b791e3d652e75c68cb97c\n";
