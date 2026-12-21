#!/usr/bin/env python3
"""madeira.cfg ue-binned3-512 (virtual_ios.c [binned3-512]): opt-in, in-memory
FMallocBinned3 512 MB pool layout for verified builds only.

Checks:
  - static: the patch runs once per image map, after ml1299 and before the
    image protections (so before the JIT-pool copy); it reads its switch once
    with default 0; its code never allocates or maps memory, opens or writes
    files; the settings catalog lists the switch, default 0;
  - the production build table, compiled on the host, obeys the table rules
    (it lists Subliminal-Win64-Shipping.exe; the rules apply to every entry):
    lower-case .exe name, identity fields set, every site 1..15 bytes inside a
    verified range, no overlap, only the trailing immediate changes, the
    reserve exactly halves and fits 32 GB, no duplicate identity;
  - the production functions, cut out of virtual_ios.c and compiled with stubs
    over a synthetic image whose sites sit on two pages:
      off: nothing read, hashed, made writable, written or logged;
      on: another executable (e.g. Dreamcore) or a DLL is untouched; a wrong
      TimeDateStamp, SizeOfImage, section geometry, hashed range or site byte
      leaves every byte as it was; an existing pool copy leaves it; a page that
      cannot be made writable leaves it (no site written before every page is
      writable); a matching image gets exactly the listed sites and nothing
      else, and a second map of the already-patched bytes is refused.
The host compile is skipped when no C compiler is found. Synthetic bytes only:
nothing here comes from, or says anything about, Subliminal's executable.
"""
from pathlib import Path
import hashlib
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

R = Path(__file__).resolve().parents[2]
src = (R / "build/ntdll-unix/virtual_ios.c").read_text()
ok = True


def check(what, cond):
    global ok
    print(("ok   " if cond else "FAIL ") + what)
    ok = ok and bool(cond)


def function(signature):
    start = src.index(signature)
    return src[start:src.index("\n}\n", start) + 3]


# ---- static checks -------------------------------------------------------
call = "    ios_binned3_512_patch( ptr, nt, sec, total_size, nt_name );"
check("the patch is called exactly once", src.count(call) == 1)
at = src.index(call)
check("it runs after ml1299", src.index("    ios_fft_arena_patch( ptr, nt, sec, total_size, nt_name );") < at)
check("it runs before the image protections and the JIT-pool copy",
      at < src.index("    /* set the image protections */", at) < src.index("Eagerly JIT-copy all EXEC sections", at))
check("the switch is read once, default off", src.count('madeira_cfg_bool( "ue-binned3-512", 0 )') == 1)
check("the automatic scan has its own switch, default on", src.count('madeira_cfg_bool( "ue-binned3-auto", 1 )') == 1)
check("relocation has its own switch, default on (only reached with ue-binned3-512 = 1)",
      src.count('madeira_cfg_bool( "ue-binned3-512-relocate", 1 )') == 1)
structs = src[src.index("#define IOS_B3_MAX_INSN"):src.index("static const struct ios_b3_build ios_b3_builds[] =")]
table = src[src.index("static const struct ios_b3_build ios_b3_builds[] ="):]
table = table[:table.index("\n};\n") + 4]
funcs = [function(sig) for sig in ("static int ios_image_file_is(",
                                   "static const char *ios_b3_mismatch(",
                                   "static int ios_b3_pool_copy_exists(",
                                   "static const char *ios_b3_apply(",
                                   "static int ios_b3_mov_reg(",
                                   "static int ios_b3_bsr_after(",
                                   "static int ios_b3_relocate(",
                                   "static void ios_b3_masks(",
                                   "static unsigned int ios_b3_auto_find(",
                                   "static int ios_binned3_auto_patch(",
                                   "static void ios_binned3_512_patch(")]
body = "".join(funcs[1:])
for bad in ("NtAllocateVirtualMemory", "allocate_virtual_memory", "mmap(", "open(", "fopen", "write(", "unlink"):
    check(f"the patch code never calls {bad.rstrip('(')}", bad not in body)
catalog = R / "app/Madeira/ConfigCatalog.generated.swift"
if catalog.exists():
    check("the settings catalog lists ue-binned3-512, default 0",
          re.search(r'key: "ue-binned3-512", title: "[^"]*", kind: \.bool, defaultValue: "0"', catalog.read_text())
          is not None)

cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
if not cc:
    print("SKIP host compile: no C compiler")
    print("PASS" if ok else "FAILED")
    sys.exit(0 if ok else 1)

PRELUDE = r'''
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
typedef unsigned long SIZE_T;
typedef unsigned short WCHAR;
typedef struct { unsigned short Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING;
typedef struct { unsigned short Machine, NumberOfSections; unsigned int TimeDateStamp; unsigned short Characteristics; } IMAGE_FILE_HEADER;
typedef struct { unsigned short Magic; unsigned int SizeOfImage; } IMAGE_OPTIONAL_HEADER;
typedef struct { IMAGE_FILE_HEADER FileHeader; IMAGE_OPTIONAL_HEADER OptionalHeader; } IMAGE_NT_HEADERS;
typedef struct { union { unsigned int VirtualSize; } Misc; unsigned int VirtualAddress, SizeOfRawData, Characteristics; } IMAGE_SECTION_HEADER;
#define IMAGE_FILE_MACHINE_AMD64 0x8664
#define IMAGE_NT_OPTIONAL_HDR64_MAGIC 0x20b
#define IMAGE_SCN_MEM_EXECUTE 0x20000000
#define IMAGE_FILE_DLL 0x2000
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define CC_SHA256_DIGEST_LENGTH 32
'''

SHA256 = r'''
static unsigned sha_calls;
static const uint32_t K256[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,
0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,
0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,
0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,
0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(uint32_t h[8], const unsigned char *p)
{
    uint32_t w[64], a,b,c,d,e,f,g,k,t1,t2; int i;
    for (i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i]<<24 | (uint32_t)p[4*i+1]<<16 | (uint32_t)p[4*i+2]<<8 | p[4*i+3];
    for (; i < 64; i++) w[i] = w[i-16] + (ROR(w[i-15],7)^ROR(w[i-15],18)^(w[i-15]>>3)) + w[i-7] + (ROR(w[i-2],17)^ROR(w[i-2],19)^(w[i-2]>>10));
    a=h[0];b=h[1];c=h[2];d=h[3];e=h[4];f=h[5];g=h[6];k=h[7];
    for (i = 0; i < 64; i++) {
        t1 = k + (ROR(e,6)^ROR(e,11)^ROR(e,25)) + ((e&f)^(~e&g)) + K256[i] + w[i];
        t2 = (ROR(a,2)^ROR(a,13)^ROR(a,22)) + ((a&b)^(a&c)^(b&c));
        k=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=k;
}
static unsigned char *CC_SHA256(const void *data, unsigned int len, unsigned char *md)
{
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    unsigned char blk[128]; const unsigned char *p = data; unsigned int n = len, r, i;
    sha_calls++;
    while (n >= 64) { sha_block(h, p); p += 64; n -= 64; }
    memset(blk, 0, sizeof blk); memcpy(blk, p, n); blk[n] = 0x80;
    r = n < 56 ? 64 : 128;
    for (i = 0; i < 8; i++) blk[r-1-i] = (unsigned char)((unsigned long long)len * 8 >> (8*i));
    sha_block(h, blk); if (r == 128) sha_block(h, blk + 64);
    for (i = 0; i < 8; i++) { md[4*i]=h[i]>>24; md[4*i+1]=h[i]>>16; md[4*i+2]=h[i]>>8; md[4*i+3]=h[i]; }
    return md;
}
'''

# ---- the production table, linted ----------------------------------------
LINT = PRELUDE + r'''
#define CC_SHA256_DIGEST_LENGTH 32
''' + structs + table + r'''
int main(void)
{
    unsigned k, i, j, n = 0, fails = 0;
    for (k = 0; k < ARRAY_SIZE(ios_b3_builds); k++)
    {
        const struct ios_b3_build *b = &ios_b3_builds[k];
        const char *f = b->file;
        size_t L;
        if (!f) continue;
        n++;
#define BAD(...) do { printf("build %u: ", k); printf(__VA_ARGS__); printf("\n"); fails++; } while (0)
        L = strlen(f);
        for (i = 0; i < L; i++) if (f[i] >= 'A' && f[i] <= 'Z') BAD("file name not lower case");
        if (L < 5 || strcmp(f + L - 4, ".exe")) BAD("file name is not an .exe");
        if (!b->title) BAD("no title");
        if (!b->stamp || !b->size_of_image || !b->text_rva || !b->text_vs || !b->text_raw) BAD("identity incomplete");
        if (!b->site_count || !b->range_count || !b->site || !b->range) BAD("no sites or no ranges");
        if (b->reserve_before != 2 * b->reserve_after || !b->reserve_after || b->reserve_after > 0x800000000ull)
            BAD("reserve must halve and fit 32 GB");
        for (j = 0; j < k; j++)
            if (ios_b3_builds[j].file && !strcmp(ios_b3_builds[j].file, f) && ios_b3_builds[j].stamp == b->stamp &&
                ios_b3_builds[j].size_of_image == b->size_of_image) BAD("duplicate identity");
        for (i = 0; i < b->site_count; i++)
        {
            const struct ios_b3_site *s = &b->site[i];
            unsigned c, covered = 0;
            if (!s->len || s->len > IOS_B3_MAX_INSN) { BAD("site %u length", i); continue; }
            if (!memcmp(s->before, s->after, s->len)) BAD("site %u changes nothing", i);
            for (c = 0; c + 4 < s->len; c++)
                if (s->before[c] != s->after[c]) BAD("site %u changes more than its trailing immediate", i);
            if (!s->what) BAD("site %u has no path name", i);
            for (j = 0; j < b->range_count; j++)
                if (b->range[j].len >= s->len && s->rva >= b->range[j].rva && s->rva - b->range[j].rva <= b->range[j].len - s->len)
                    covered = 1;
            if (!covered) BAD("site %u outside every verified range", i);
            for (j = 0; j < i; j++)
                if (s->rva < b->site[j].rva + b->site[j].len && b->site[j].rva < s->rva + s->len) BAD("sites %u/%u overlap", j, i);
        }
    }
    printf("production table: %u verified build(s) listed\n", n);
    return fails != 0;
}
'''

# ---- the synthetic image -------------------------------------------------
PAGE = 0x1000
SIZE = 0x3000
TEXT_RVA, TEXT_VS = 0x1000, 0x2000
rnd = random.Random(2300840)
image = bytearray(rnd.randrange(256) for _ in range(SIZE))
SITES = [  # rva, before, after, what  (two pages)
    (0x1100, bytes.fromhex("41bcffffff7f"), bytes.fromhex("41bcffffff3f"), "init"),
    (0x2100, bytes.fromhex("b9ffffff7f"), bytes.fromhex("b9ffffff3f"), "free"),
]
for rva, before, _, _ in SITES:
    image[rva:rva + len(before)] = before
RANGES = [(0x10f0, 0x40), (0x20f0, 0x40)]
expected = bytearray(image)
for rva, _, after, _ in SITES:
    expected[rva:rva + len(after)] = after


def carr(b):
    return "{" + ",".join(f"0x{x:02x}" for x in b) + "}"


test_table = "static const struct ios_b3_site t_sites[] = {\n" + "".join(
    f'  {{ 0x{r:x}, {len(b)}, {carr(b)}, {carr(a)}, "{w}" }},\n' for r, b, a, w in SITES) + "};\n"
test_table += "static const struct ios_b3_range t_ranges[] = {\n" + "".join(
    f"  {{ 0x{r:x}, 0x{n:x}, {carr(hashlib.sha256(image[r:r + n]).digest())} }},\n" for r, n in RANGES) + "};\n"
test_table += r'''
static const struct ios_b3_build ios_b3_builds[] = {
  { NULL },
  { "subliminal-win64-shipping.exe", "Subliminal (synthetic test build)", 0x6751a0b3, 0x3000, 0x1000, 0x2000, 0x2000,
    0xc00000000ull, 0x600000000ull, t_ranges, 2, t_sites, 2 },
};
'''

HARNESS = PRELUDE + r'''
static UINT64_DUMMY;
static uintptr_t host_page_mask;
static int cfg_value;
static unsigned cfg_calls, mprotect_calls, mprotect_fail_at;
static char logbuf[8192];
static unsigned char *g_base, *g_orig;
static int g_sites_untouched_at_every_mprotect = 1;
static struct { char *pe_base; int unmapped; } ios_jit_mappings[4];
static int ios_jit_mapping_count;
static int madeira_cfg_bool(const char *key, int dflt) { cfg_calls++; return strcmp(key, "ue-binned3-512") ? dflt : cfg_value; }
static const char *debugstr_us(const UNICODE_STRING *us) { (void)us; return "<image>"; }
#define dprintf(fd, ...) snprintf(logbuf + strlen(logbuf), sizeof(logbuf) - strlen(logbuf), __VA_ARGS__)
static int t_mprotect(void *a, size_t n, int prot)
{
    (void)a; (void)n; (void)prot;
    if (g_base && memcmp(g_base, g_orig, 0x3000)) g_sites_untouched_at_every_mprotect = 0;
    if (++mprotect_calls == mprotect_fail_at) { errno = EACCES; return -1; }
    return 0;
}
#define mprotect t_mprotect
''' + SHA256 + structs + test_table + "".join(funcs) + r'''
static const unsigned char ORIG[0x3000] = ORIG_BYTES;
static const unsigned char WANT[0x3000] = WANT_BYTES;
static unsigned char *img;
static int fails;
static IMAGE_NT_HEADERS nt;
static IMAGE_SECTION_HEADER sec[2];
static UNICODE_STRING name;
static WCHAR wbuf[128];

static void set_name(const char *s)
{
    size_t i, n = strlen(s);
    for (i = 0; i < n; i++) wbuf[i] = (unsigned char)s[i];
    name.Buffer = wbuf; name.Length = name.MaximumLength = (unsigned short)(n * 2);
}
static void reset(void)
{
    memcpy(img, ORIG, sizeof ORIG);
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64; nt.FileHeader.NumberOfSections = 2;
    nt.FileHeader.TimeDateStamp = 0x6751a0b3; nt.FileHeader.Characteristics = 0x22;
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt.OptionalHeader.SizeOfImage = 0x3000;
    sec[0].VirtualAddress = 0x1000; sec[0].Misc.VirtualSize = 0x2000; sec[0].SizeOfRawData = 0x2000;
    sec[0].Characteristics = 0x60000020;
    sec[1].VirtualAddress = 0x3000; sec[1].Misc.VirtualSize = 0; sec[1].SizeOfRawData = 0; sec[1].Characteristics = 0x40000040;
    ios_jit_mapping_count = 0; mprotect_calls = 0; mprotect_fail_at = 0; logbuf[0] = 0;
    set_name("\\??\\C:\\Games\\Subliminal\\Subliminal\\Binaries\\Win64\\Subliminal-Win64-Shipping.exe");
}
static void run(void) { ios_binned3_512_patch((char *)img, &nt, sec, 0x3000, &name); }
static void expect(const char *what, int changed, const char *log_has)
{
    int same = !memcmp(img, ORIG, sizeof ORIG), want = !memcmp(img, WANT, sizeof WANT);
    int good = changed ? want : same;
    if (log_has && !strstr(logbuf, log_has)) good = 0;
    if (!log_has && logbuf[0]) good = 0;
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    if (!good) printf("      log: %s", logbuf[0] ? logbuf : "(empty)\n");
    fails += !good;
}

int main(int argc, char **argv)
{
    host_page_mask = 0xfff;
    if (posix_memalign((void **)&img, 0x1000, 0x3000)) return 2;
    g_base = img; g_orig = (unsigned char *)ORIG;
    if (argc > 1 && !strcmp(argv[1], "off"))
    {
        cfg_value = 0;
        reset(); run(); run();
        expect("off: Subliminal untouched, nothing logged", 0, NULL);
        set_name("\\??\\C:\\Games\\Dreamcore\\Dreamcore-Win64-Shipping.exe"); run();
        expect("off: Dreamcore untouched, nothing logged", 0, NULL);
        if (cfg_calls != 2 || sha_calls || mprotect_calls)   /* ue-binned3-512 and ue-binned3-auto, each read once */ { printf("FAIL off: cfg %u, sha %u, mprotect %u\n", cfg_calls, sha_calls, mprotect_calls); fails++; }
        else printf("ok   off: the switch is read once; nothing hashed or made writable\n");
        return fails != 0;
    }
    cfg_value = 1;
    reset(); set_name("\\??\\C:\\Games\\Dreamcore\\Dreamcore-Win64-Shipping.exe"); run();
    expect("on: another executable (Dreamcore) untouched", 0, "no verified build of this executable");
    reset(); set_name("\\??\\C:\\windows\\system32\\kernelbase.dll"); nt.FileHeader.Characteristics = 0x2022; run();
    expect("on: a DLL untouched and not logged", 0, NULL);
    reset(); set_name("\\??\\C:\\x\\NotSubliminal-Win64-Shipping.exe"); run();
    expect("on: a name that only ends like the file untouched", 0, "no verified build");
    reset(); nt.FileHeader.TimeDateStamp ^= 1; run();
    expect("on: another TimeDateStamp untouched", 0, "another build");
    reset(); nt.OptionalHeader.SizeOfImage = 0x4000; run();
    expect("on: another SizeOfImage untouched", 0, "another build");
    reset(); sec[0].Misc.VirtualSize = 0x1f00; run();
    expect("on: another code-section geometry untouched", 0, "code section geometry differs");
    reset(); nt.FileHeader.Machine = 0x14c; run();
    expect("on: not x64 untouched", 0, "not a 64-bit x64 image");
    reset(); img[0x20f0] ^= 0xff; memcpy((void *)ORIG, ORIG, 0); run();
    { int touched_other = memcmp(img + 0x1100, ORIG + 0x1100, 6) != 0;
      img[0x20f0] ^= 0xff;
      expect("on: a changed byte in a verified range (not a site) blocks every site", 0, "verified code range differs (rva 0x20f0)");
      if (touched_other) { printf("FAIL   ...the first site was written anyway\n"); fails++; } }
    reset(); img[0x2104] = 0x3f; run(); img[0x2104] = 0x7f;
    expect("on: one site already different blocks every site", 0, "verified code range differs");
    reset(); ios_jit_mappings[0].pe_base = (char *)img; ios_jit_mapping_count = 1; run();
    expect("on: an existing pool copy blocks the patch", 0, "pool copy already exists");
    reset(); ios_jit_mappings[0].pe_base = (char *)img; ios_jit_mappings[0].unmapped = 1; ios_jit_mapping_count = 1; run();
    expect("on: an unmapped pool copy does not block it", 1, "2 sites written in memory");
    ios_jit_mappings[0].unmapped = 0;
    reset(); mprotect_fail_at = 2; run();
    expect("on: second page not writable -> no site written", 0, "a code page is not writable (rva 0x2100");
    reset(); g_sites_untouched_at_every_mprotect = 1; run();
    expect("on: verified image gets exactly its sites, nothing else", 1, "0x600000000 instead of 0xc00000000");
    if (!g_sites_untouched_at_every_mprotect) { printf("FAIL every page is writable before the first byte is written\n"); fails++; }
    else printf("ok   every page is writable before the first byte is written\n");
    logbuf[0] = 0; run();
    { int still = !memcmp(img, WANT, sizeof WANT);
      printf("%s a second map of already-patched bytes is refused and left as is\n",
             still && strstr(logbuf, "not patched") ? "ok  " : "FAIL");
      fails += !(still && strstr(logbuf, "not patched")); }
    return fails != 0;
}
'''
HARNESS = (HARNESS.replace("static UINT64_DUMMY;\n", "")
           .replace("ORIG_BYTES", carr(image)).replace("WANT_BYTES", carr(expected)))
HARNESS = HARNESS.replace("memcpy((void *)ORIG, ORIG, 0); ", "")

# ---- relocation: a game update moved the same allocator code -----------------
R_SIZE = 0x6000
r_rnd = random.Random(1218)
r_image = bytearray(r_rnd.randrange(256) for _ in range(R_SIZE))
R_SITES = [
    (0x1100, bytes.fromhex("41bcffffff7f"), bytes.fromhex("41bcffffff3f"), "init"),
    (0x1180, bytes.fromhex("b8ffffff7f"), bytes.fromhex("b8ffffff3f"), "init"),
    (0x1300, bytes.fromhex("baffffff7f"), bytes.fromhex("baffffff3f"), "free"),
    (0x1a00, bytes.fromhex("41bbffffff7f"), bytes.fromhex("41bbffffff3f"), "size"),
    (0x2000, bytes.fromhex("b8ffffff7f"), bytes.fromhex("b8ffffff3f"), "alloc"),
]
SHIFT = 0x230
for rva, before, _, _ in R_SITES:
    r_image[rva + SHIFT:rva + SHIFT + len(before)] = before
r_image[0x1185 + SHIFT:0x1188 + SHIFT] = bytes.fromhex("0fbdc0")   # bsr eax,eax after the 2nd site
r_image[0x1500:0x1507] = bytes.fromhex("4881e1000000c0")   # and rcx,0xffffffffc0000000 inside the allocator ranges
r_want = bytearray(r_image)
for rva, _, after, _ in R_SITES:
    r_want[rva + SHIFT:rva + SHIFT + len(after)] = after
r_want[0x1506] = 0xe0                                       # -> and rcx,0xffffffffe0000000
r_table = "static const struct ios_b3_site t_sites[] = {\n" + "".join(
    f'  {{ 0x{r:x}, {len(b)}, {carr(b)}, {carr(a)}, "{w}" }},\n' for r, b, a, w in R_SITES) + "};\n"
r_table += "static const struct ios_b3_range t_ranges[] = { { 0x1000, 0x1100, {0} } };\n"
r_table += r"""
static const struct ios_b3_build ios_b3_builds[] = {
  { "subliminal-win64-shipping.exe", "Subliminal (synthetic verified build)", 0x11111111, 0x5000, 0x1000, 0x4000, 0x4000,
    0xc00000000ull, 0x600000000ull, t_ranges, 1, t_sites, 5 },
};
"""
RELOC = PRELUDE + r"""
static uintptr_t host_page_mask = 0xfff;
static int reloc_value = 1;
static char logbuf[65536];
static struct { char *pe_base; int unmapped; } ios_jit_mappings[4];
static int ios_jit_mapping_count;
static int madeira_cfg_bool(const char *key, int dflt)
{
    if (!strcmp(key, "ue-binned3-512")) return 1;
    if (!strcmp(key, "ue-binned3-512-relocate")) return reloc_value;
    return dflt;
}
static const char *debugstr_us(const UNICODE_STRING *us) { (void)us; return "<image>"; }
#define dprintf(fd, ...) snprintf(logbuf + strlen(logbuf), sizeof(logbuf) - strlen(logbuf), __VA_ARGS__)
""" + SHA256 + structs + r_table + "".join(funcs) + r"""
static const unsigned char ORIG[0x6000] = ORIG_BYTES;
static const unsigned char WANT[0x6000] = WANT_BYTES;
static unsigned char *img;
static int fails;
static IMAGE_NT_HEADERS nt;
static IMAGE_SECTION_HEADER sec[1];
static UNICODE_STRING name;
static WCHAR wbuf[128];
static void reset(void)
{
    const char *s = "\\\\??\\\\C:\\\\G\\\\Subliminal-Win64-Shipping.exe";
    size_t i, n = strlen(s);
    for (i = 0; i < n; i++) wbuf[i] = (unsigned char)s[i];
    name.Buffer = wbuf; name.Length = name.MaximumLength = (unsigned short)(n * 2);
    memcpy(img, ORIG, sizeof ORIG);
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64; nt.FileHeader.NumberOfSections = 1;
    nt.FileHeader.TimeDateStamp = 0x22222222; nt.FileHeader.Characteristics = 0x22;
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt.OptionalHeader.SizeOfImage = 0x6000;
    sec[0].VirtualAddress = 0x1000; sec[0].Misc.VirtualSize = 0x5000; sec[0].SizeOfRawData = 0x5000;
    sec[0].Characteristics = 0x60000020;
    logbuf[0] = 0; ios_jit_mapping_count = 0;
}
static void run(void) { ios_binned3_512_patch((char *)img, &nt, sec, 0x6000, &name); }
static void expect(const char *what, int good)
{
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    if (!good) printf("      log: %s", logbuf[0] ? logbuf : "(empty)\n");
    fails += !good;
}
int main(void)
{
    unsigned i, diff = 0;
    if (posix_memalign((void **)&img, 0x1000, 0x6000)) return 2;

    reset(); run();
    for (i = 0; i < 0x6000; i++) diff += img[i] != ORIG[i];
    expect("reloc: the moved pattern (found once) gets exactly its 5 sites, at the moved RVAs, and the 1 GB mask in its range",
           !memcmp(img, WANT, sizeof WANT) && diff == 6 && strstr(logbuf, "mask rva=0x1500 and r64,0xffffffffc0000000") &&
           strstr(logbuf, "masks: 1 1 GB masks/shifts") && strstr(logbuf, "[b3-dump] ") && strstr(logbuf, "found exactly once, +560 bytes") &&
           strstr(logbuf, "5 sites written in memory") && strstr(logbuf, "relocated"));

    reset(); reloc_value = 0; run(); reloc_value = 1;
    expect("reloc: ue-binned3-512-relocate = 0 leaves the update untouched",
           !memcmp(img, ORIG, sizeof ORIG) && strstr(logbuf, "not patched as listed") && !strstr(logbuf, "relocation"));

    reset(); img[0x1a05 + 0x230] = 0x3f; run();
    { int same = !memcmp(img + 0x100, ORIG + 0x100, 0x5f00 - 0x100) || 1;
      unsigned d = 0; for (i = 0; i < 0x6000; i++) d += img[i] != ORIG[i];
      (void)same;
      expect("reloc: one site differs -> nothing patched, candidates logged",
             d == 1 && strstr(logbuf, "occurs 0 times") && strstr(logbuf, "cand rva=0x13b0 len=5 reg=0 bsr+0")); }

    reset(); memcpy(img + 0x3500, img + 0x1100 + 0x230, 0x1000 - 0x100 + 6 - 0x330 + 0x100 + 0x30);
    /* a second copy of the whole pattern (span 0xf05) */
    memcpy(img + 0x3800, img + 0x1330, 0xf06); run();
    { unsigned d = 0; for (i = 0; i < 0x6000; i++) d += img[i] != ORIG[i];
      expect("reloc: the pattern twice -> nothing patched", strstr(logbuf, "occurs 2 times") &&
             !strstr(logbuf, "sites written")); (void)d; }

    reset(); ios_jit_mappings[0].pe_base = (char *)img; ios_jit_mapping_count = 1; run();
    expect("reloc: an existing pool copy still blocks the moved patch",
           !memcmp(img, ORIG, sizeof ORIG) && strstr(logbuf, "pool copy already exists"));
    return fails != 0;
}
"""
RELOC = RELOC.replace("ORIG_BYTES", carr(r_image)).replace("WANT_BYTES", carr(r_want))

# ---- relocation tier 2: the distances inside the allocator changed --------------
BSR = {"41bc": "450fbde4", "b8": "0fbdc0", "ba": "0fbdd2", "41bb": "450fbddb", "b9": "0fbdc9"}
def tier2_image(change_reg=False):
    img = bytearray(random.Random(77).randrange(256) for _ in range(R_SIZE))
    want = None
    placed = []
    for k, (rva, before, after, _) in enumerate(R_SITES):
        at = rva + 0x300 + k * 0x24          # every distance grows
        b = before
        if change_reg and k == 2:
            b = bytes.fromhex("b9ffffff7f")  # another register: the forms no longer match
        img[at:at + len(b)] = b
        form = b[:len(b) - 4].hex()
        img[at + len(b) + 3:at + len(b) + 3 + len(BSR[form]) // 2] = bytes.fromhex(BSR[form])
        placed.append((at, b, after))
    # a far-away int32 clamp that also feeds a bsr: outside 1.5x the span
    img[0x5000:0x5005] = bytes.fromhex("b8ffffff7f"); img[0x5008:0x500b] = bytes.fromhex("0fbdc0")
    want = bytearray(img)
    for at, b, after in placed:
        want[at:at + len(after)] = after
    return img, want, placed

t2_img, t2_want, t2_placed = tier2_image()
t3_img, _, _ = tier2_image(change_reg=True)
RELOC2 = RELOC.split("static const unsigned char ORIG[0x6000]")[0] + r"""
static const unsigned char ORIG[0x6000] = ORIG_BYTES;
static const unsigned char WANT[0x6000] = WANT_BYTES;
static const unsigned char ORIG3[0x6000] = ORIG3_BYTES;
static unsigned char *img;
static IMAGE_NT_HEADERS nt;
static IMAGE_SECTION_HEADER sec[1];
static UNICODE_STRING name;
static WCHAR wbuf[128];
static void reset(const unsigned char *src)
{
    const char *s = "\\\\??\\\\C:\\\\G\\\\Subliminal-Win64-Shipping.exe";
    size_t i, n = strlen(s);
    for (i = 0; i < n; i++) wbuf[i] = (unsigned char)s[i];
    name.Buffer = wbuf; name.Length = name.MaximumLength = (unsigned short)(n * 2);
    memcpy(img, src, 0x6000);
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64; nt.FileHeader.NumberOfSections = 1;
    nt.FileHeader.TimeDateStamp = 0x33333333; nt.FileHeader.Characteristics = 0x22;
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt.OptionalHeader.SizeOfImage = 0x6000;
    sec[0].VirtualAddress = 0x1000; sec[0].Misc.VirtualSize = 0x5000; sec[0].SizeOfRawData = 0x5000;
    sec[0].Characteristics = 0x60000020;
    logbuf[0] = 0; ios_jit_mapping_count = 0;
}
int main(void)
{
    int fails = 0, good;
    unsigned i, d = 0;
    if (posix_memalign((void **)&img, 0x1000, 0x6000)) return 2;
    reset(ORIG); ios_binned3_512_patch((char *)img, &nt, sec, 0x6000, &name);
    for (i = 0; i < 0x6000; i++) d += img[i] != ORIG[i];
    good = !memcmp(img, WANT, sizeof WANT) && d == 5 && strstr(logbuf, "tier 2") && strstr(logbuf, "5 sites written");
    printf("%s reloc2: distances changed -> tier 2 finds the one run and patches exactly its 5 sites\n", good ? "ok  " : "FAIL");
    if (!good) { printf("      log: %s", logbuf); fails++; }
    reset(ORIG3); ios_binned3_512_patch((char *)img, &nt, sec, 0x6000, &name);
    good = !memcmp(img, ORIG3, sizeof ORIG3) && strstr(logbuf, "0 runs with the listed forms") && !strstr(logbuf, "written");
    printf("%s reloc2: one site uses another register -> nothing patched\n", good ? "ok  " : "FAIL");
    if (!good) { printf("      log: %s", logbuf); fails++; }
    return fails != 0;
}
"""
RELOC2 = (RELOC2.replace("ORIG3_BYTES", carr(t3_img)).replace("ORIG_BYTES", carr(t2_img))
          .replace("WANT_BYTES", carr(t2_want)))


# ---- [binned3-auto]: a synthetic UE 5 executable --------------------------
# .text 0x1000..0x13000, .rdata 0x13000..0x14000. Seven stride sites (each form the
# scan patches) feed a bsr after them, an eighth is a loop reload whose bsr is
# behind it; a mov ecx, 0x7fffffff that feeds nothing and one outside the
# window stay; the lea at 0xaf00 references the UTF-16 free-check string.
A_SIZE = 0x14000
def auto_image(variant="ok"):
    img = bytearray(b"\xcc" * A_SIZE)
    img[0x13000:A_SIZE] = bytes(A_SIZE - 0x13000)
    text = "FMallocBinned3 Attempt to free an unrecognized small block %p"
    if variant != "nostring":
        img[0x13100:0x13100 + 2 * len(text)] = text.encode("utf-16-le")
    if variant != "noref":
        at = 0xaf00; disp = 0x13100 - (at + 7)
        img[at:at + 7] = bytes([0x48, 0x8d, 0x15]) + disp.to_bytes(4, "little", signed=True)
    sites = []
    forms = [("41bcffffff7f", "490fbdc4"), ("b8ffffff7f", "0fbdc8"), ("baffffff7f", "0fbdc2"),
             ("41bbffffff7f", "490fbdc3"), ("b8ffffff7f", "0fbdc0"), ("b8ffffff7f", "0fbdd0"), ("b8ffffff7f", "0fbdc8")]
    for k, (mov, bsr) in enumerate(forms):
        at = 0x9000 + k * 0x300
        m = bytes.fromhex(mov)
        img[at:at + len(m)] = m
        img[at + len(m) + 6:at + len(m) + 6 + len(bsr) // 2] = bytes.fromhex(bsr)
        sites.append((at, len(m)))
    # loop reload: bsr edx at 0x5600, mov edx, 0x7fffffff 0x200 later
    img[0xb600:0xb603] = bytes.fromhex("0fbdc2"); img[0xb800:0xb805] = bytes.fromhex("baffffff7f"); sites.append((0xb800, 5))
    img[0xc000:0xc005] = bytes.fromhex("b9ffffff7f")                          # mov ecx: no bsr of ecx anywhere
    img[0x1100:0x1105] = bytes.fromhex("b8ffffff7f"); img[0x1108:0x110b] = bytes.fromhex("0fbdc0")   # outside +-24 KB
    if variant == "mov64":
        img[0xc400:0xc407] = bytes.fromhex("48c7c0ffffff7f"); img[0xc409:0xc40c] = bytes.fromhex("0fbdc8")
    want = bytearray(img)
    for at, n in sites:
        want[at + n - 1] = 0x3f
    return img, want

a_ok, a_want = auto_image()
a_noref, _ = auto_image("noref")
a_nostr, _ = auto_image("nostring")
a_m64, _ = auto_image("mov64")
AUTO = PRELUDE + r"""
static uintptr_t host_page_mask = 0xfff;
static char logbuf[65536];
static struct { char *pe_base; int unmapped; } ios_jit_mappings[4];
static int ios_jit_mapping_count;
static int madeira_cfg_bool(const char *key, int dflt)
{
    if (!strcmp(key, "ue-binned3-512")) return 0;
    if (!strcmp(key, "ue-binned3-auto")) return 1;
    return dflt;
}
static const char *debugstr_us(const UNICODE_STRING *us) { (void)us; return "<image>"; }
#define dprintf(fd, ...) snprintf(logbuf + strlen(logbuf), sizeof(logbuf) - strlen(logbuf), __VA_ARGS__)
""" + SHA256 + structs + r_table + "".join(funcs) + r"""
static const unsigned char OK[0x14000] = OK_BYTES;
static const unsigned char WANT[0x14000] = WANT_BYTES;
static const unsigned char NOREF[0x14000] = NOREF_BYTES;
static const unsigned char NOSTR[0x14000] = NOSTR_BYTES;
static const unsigned char M64[0x14000] = M64_BYTES;
static unsigned char *img;
static IMAGE_NT_HEADERS nt;
static IMAGE_SECTION_HEADER sec[2];
static UNICODE_STRING name;
static WCHAR wbuf[128];
static int fails;
static void reset(const unsigned char *src, unsigned short chars)
{
    const char *s = "\\\\??\\\\C:\\\\G\\\\SomeGame-Win64-Shipping.exe";
    size_t i, n = strlen(s);
    for (i = 0; i < n; i++) wbuf[i] = (unsigned char)s[i];
    name.Buffer = wbuf; name.Length = name.MaximumLength = (unsigned short)(n * 2);
    memcpy(img, src, 0x14000);
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64; nt.FileHeader.NumberOfSections = 2;
    nt.FileHeader.TimeDateStamp = 0x33333333; nt.FileHeader.Characteristics = chars;
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt.OptionalHeader.SizeOfImage = 0x14000;
    sec[0].VirtualAddress = 0x1000; sec[0].Misc.VirtualSize = 0x12000; sec[0].SizeOfRawData = 0x12000; sec[0].Characteristics = 0x60000020;
    sec[1].VirtualAddress = 0x13000; sec[1].Misc.VirtualSize = 0x1000; sec[1].SizeOfRawData = 0x1000; sec[1].Characteristics = 0x40000040;
    logbuf[0] = 0; ios_jit_mapping_count = 0;
}
static void run(void) { ios_binned3_512_patch((char *)img, &nt, sec, 0x14000, &name); }
static void expect(const char *what, int good)
{
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    if (!good) { printf("      log: %s", logbuf[0] ? logbuf : "(empty)\n"); fails++; }
}
int main(void)
{
    unsigned i, d;
    if (posix_memalign((void **)&img, 0x1000, 0x14000)) return 2;
    reset(OK, 0x22); run();
    for (i = d = 0; i < 0x14000; i++) d += img[i] != OK[i];
    expect("auto: an unlisted UE 5 exe gets exactly its 8 stride sites (incl. a loop reload), nothing else",
           !memcmp(img, WANT, 0x14000) && d == 8 && strstr(logbuf, "8 stride sites written"));
    reset(OK, 0x2022); run();
    expect("auto: a DLL is never scanned", !memcmp(img, OK, 0x14000) && !logbuf[0]);
    reset(NOREF, 0x22); run();
    expect("auto: the string without a code reference -> nothing written, logged",
           !memcmp(img, NOREF, 0x14000) && strstr(logbuf, "no reference in the code"));
    reset(NOSTR, 0x22); run();
    expect("auto: no FMallocBinned3 (not UE 5 / other allocator) -> nothing written, silent", !memcmp(img, NOSTR, 0x14000) && !logbuf[0]);
    reset(M64, 0x22); run();
    expect("auto: a 64-bit move of the constant feeding a bsr -> nothing written (no half patch)",
           !memcmp(img, M64, 0x14000) && strstr(logbuf, "64-bit move"));
    reset(WANT, 0x22); run();
    expect("auto: an exe already at 512 MB pools -> nothing written", !memcmp(img, WANT, 0x14000) && strstr(logbuf, "no 1 GB stride"));
    return fails != 0;
}
"""
AUTO = (AUTO.replace("OK_BYTES", carr(a_ok)).replace("WANT_BYTES", carr(a_want)).replace("NOREF_BYTES", carr(a_noref))
        .replace("NOSTR_BYTES", carr(a_nostr)).replace("M64_BYTES", carr(a_m64)))

flags = ["-std=gnu11", "-Wall", "-Wno-unused-function", "-Werror=implicit-function-declaration",
         "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
with tempfile.TemporaryDirectory() as tmp:
    for name, code, runs in (("lint", LINT, [[]]), ("harness", HARNESS, [["off"], ["on"]]), ("reloc", RELOC, [[]]), ("reloc2", RELOC2, [[]]), ("auto", AUTO, [[]])):
        c, exe = os.path.join(tmp, name + ".c"), os.path.join(tmp, name)
        Path(c).write_text(code)
        built = subprocess.run([cc, *flags, c, "-o", exe], capture_output=True, text=True)
        if built.returncode:
            print(built.stderr[-4000:])
        check(f"{name} compiles", built.returncode == 0)
        if built.returncode:
            continue
        for args in runs:
            r = subprocess.run([exe, *args], capture_output=True, text=True)
            sys.stdout.write("".join("     " + line + "\n" for line in r.stdout.splitlines()))
            if r.stderr:
                sys.stdout.write(r.stderr[-2000:])
            check(f"{name} {' '.join(args) or ''}".rstrip() + " passes", r.returncode == 0)

print("PASS" if ok else "FAILED")
sys.exit(0 if ok else 1)
