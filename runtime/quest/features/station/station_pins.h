// Pins for the equipment-station look (lane ST1). Every value MEASURED from the station script lib inside the fixed app
// (evr-quest-2.apk: lib/arm64-v8a/libe0fdfda9a944e8ff.so, md5 0837eff641d2b74871b5ca0f1a2b7a05; its .symtab is not
// stripped) and libvrapi.so (md5 ef3a8330..., exported data symbol re33_ec_page). Evidence per pin:
// port-scratch/ST1/station-pins.tsv. The lib is Ducky's lift of EchoCombat 2.0.6's station script;
// its first-load vaddr is 0, so a vaddr here is an offset from the lib's load address (dl_iterate_phdr's dlpi_addr).
#pragma once

#include <cstdint>

namespace evr::quest::station::pins {

constexpr const char* kLibName = "libe0fdfda9a944e8ff.so";

// execute_node_34396d3 (the per-cell newposition): its first 16 bytes.
constexpr uint64_t kNodeVaddr = 0xfb6c;
constexpr uint8_t kNodeHead[16] = {0xfd, 0x7b, 0xba, 0xa9, 0xfc, 0x6f, 0x01, 0xa9,
                                   0xfa, 0x67, 0x02, 0xa9, 0xf8, 0x5f, 0x03, 0xa9};

// Inside it, 0xfde0..0xfe28: type <= 2; pg = ldar [lib + 0x36788]; n = ldarb [pg + type + 0xed4]; n && cell >= n ->
// position (100000, 100000). The adrp/add pair at +12/+16 is what makes kPgVaddr the cache this code reads.
constexpr uint64_t kWindowVaddr = 0xfde0;
constexpr uint8_t kWindow[72] = {
    0x5b, 0x03, 0x40, 0xb9, 0x7f, 0x0b, 0x00, 0x71, 0x88, 0x02, 0x00, 0x54, 0x3c, 0x01, 0x00, 0xf0, 0x9c, 0x23,
    0x1e, 0x91, 0x80, 0xff, 0xdf, 0xc8, 0x80, 0x01, 0x00, 0xb4, 0x08, 0x00, 0x1b, 0x8b, 0x08, 0x51, 0x3b, 0x91,
    0x08, 0xfd, 0xdf, 0x08, 0x88, 0x01, 0x00, 0x34, 0x49, 0x07, 0x40, 0xb9, 0x3f, 0x01, 0x08, 0x6b, 0x2b, 0x01,
    0x00, 0x54, 0x08, 0x00, 0x8a, 0x52, 0x68, 0xf8, 0xa8, 0x72, 0xe8, 0x23, 0x02, 0x29, 0x05, 0x00, 0x00, 0x14};

// re9sf_ecpage's static page pointer (.bss, 8 bytes): NULL until the station's first cell, then &re33_ec_page.
constexpr uint64_t kPgVaddr = 0x36788;

// Ducky's page (libvrapi.so's re33_ec_page): the cells the station reads, one byte per gear type (0 = not published),
// and where PC's VeilNet puts its layout bytes (mailbox +38h..+3Dh; the 2.0.6 lift on Quest does not read them).
constexpr const char* kEcPageSymbol = "re33_ec_page";
constexpr uint32_t kCellsInPage = 0xed4;   // RULES mailbox (+0xEC0) + 0x14
constexpr uint32_t kLayoutInPage = 0xef8;  // mailbox + 0x38: y (3 bytes), then centre (3 bytes)

}  // namespace evr::quest::station::pins
