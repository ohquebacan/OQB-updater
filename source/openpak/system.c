// SPDX-License-Identifier: AGPL-3.0-only
#include "system.h"
#include "boot_path.h"
#include "hosts.h"
#include "ksp.h"
#include "fetchd_asset.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#ifdef OPENPAK_HOST_TEST
#include <openssl/sha.h>
#ifndef OPENPAK_INSPECTOR
#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#endif
#define ASSET "romfs/"
static void hash(uint8_t out[32], const void *data, size_t n) { SHA256(data, n, out); }
#else
#include <switch.h>
#include "installtrust.h"
#ifndef OPENPAK_INSPECTOR
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>
#endif
#define ASSET "romfs:/openpak/"
static void hash(uint8_t out[32], const void *data, size_t n) { sha256CalculateHash(out, data, n); }
#endif

#define STATE "/switch/openpak/system"
#define HOC_DIR STATE "/hoc"
#define HOC_TITLE "/atmosphere/contents/00FF0000636C6BFF"
#define HOC_ON HOC_DIR "/active"
#define HOC_ADD HOC_DIR "/enabling"
#define HOC_DROP HOC_DIR "/disabling"
#define HOC_ACCEPT HOC_DIR "/accepted-1"
#define HOC_BOOT HOC_DIR "/boot"
#define HOC_SHA "01dbf9780f78ee99ed7f1f5cd31bc2e6b169033f645f9f4010d09a94c4d4a0da"
#define PACKAGE "/atmosphere/package3"
#define STORE "/atmosphere/contents/0100000000000800/romfs/ssl_TrustedCerts.bdf"
#define CACHE "/atmosphere/contents/0100000000000800/romfs_metadata.bin"
#define STOCK_SHA256 "a5b37d0a0d9f7be9dd116fb353d774ed96eccff8a6bc72d65ca3d9c9e970b1f8"
#define PACKAGE_SIZE 0x800000
#define BOOT "/bootloader/hekate_ipl.ini"
#define OPENPAK_INI "/bootloader/ini/openpak.ini"
#define BOOT_MODE_FILE STATE "/boot.mode"
#define AUTOBOOT_ORIG STATE "/autoboot.original"
#define OPENPAK_BOOT_BEGIN "# OpenPak start"
#define OPENPAK_BOOT_END "# OpenPak end"
#define OPENPAK_PACKAGE "/atmosphere/package3-openpak"
#define EXOSPHERE "/exosphere.ini"
#define PATCHES "/bootloader/patches.ini"
#define EMUMMC_INI "/emuMMC/emummc.ini"
#define KSP_LOG STATE "/save-data-cloud.log"
#define KSP_PREVIOUS STATE "/patches.ini.previous"
#define KSP_RETAIL_MODULUS "/config/openpak/ksp-retail-modulus.bin"
#define PROD_KEYS "/switch/prod.keys"
#define PROD_KEYS_ALT "/prod.keys"
#define KSP_ABSENT STATE "/patches.absent"
#define KSP_DRY_RUN "/switch/openpak/save-data-cloud.dry-run"
#define CLIENT_CERT_SAVED STATE "/ssl_client.pem"
#define CLIENT_KEY_SAVED  STATE "/ssl_client_key.pem"
#define CLIENT_CERT_BIND  STATE "/ssl_client.bind"
#define CLIENT_CERT_LIVE  "/atmosphere/config/openpak/ssl_client.pem"
#define CLIENT_KEY_LIVE   "/atmosphere/config/openpak/ssl_client_key.pem"
#define CLIENT_CERT_DER   "/atmosphere/config/openpak/ssl_client.der"
#define CLIENT_KEY_DER    "/atmosphere/config/openpak/ssl_client_key.der"
#define CLIENT_CERT_P12   "/atmosphere/config/openpak/ssl_client.p12"
#define CLIENT_PEM_MAX    8192
#define QLAUNCH_BRAND_LIVE "/atmosphere/config/openpak/qlaunch_brand.bin"
#define QLAUNCH_BRAND_SIZE 49952
#define HOME_SETTINGS_LIVE "/atmosphere/config/openpak/home_settings.ini"
#define QLAUNCH_DIR        "/atmosphere/contents/0100000000001000"
#define QLAUNCH_META       QLAUNCH_DIR "/romfs_metadata.bin"
#define QLAUNCH_ROMFS_DIR  QLAUNCH_DIR "/romfs"
#define QLAUNCH_ROMFS_BIN  QLAUNCH_DIR "/romfs.bin"

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static void put32(uint8_t *p, uint32_t v) {
    for (int i=0; i<4; ++i) p[i]=(uint8_t)(v>>(i*8));
}
static void hash_hex(const void *data, size_t size, char hex[65]) {
    uint8_t digest[32];
    hash(digest, data, size);
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    hex[64] = '\0';
}
static bool fingerprint(const void *data, size_t size, const char *expected) {
    char hex[65];
    hash_hex(data, size, hex);
    return strcmp(hex, expected) == 0;
}

static const char *known_older_stock_version(const char hex[65]) {
    static const struct { const char *sha256; const char *version; } older[] = {
        {"946bb5a85c35b1204dfeae230ad3415803e0848745bb41f8e0ccee4ff27a96f9", "1.12.2"},
        {"04fe3d5f457ec25f93921a2337c94ad7918e90ca141312be6272009c22005dae", "1.12.2"},
        {"94c2e6f7e438571c51964b2d730c6cc7ab5557e19b2fd0315878c004dd8d56a6", "1.12.1"},
        {"3cc9d6ca5688e403c36974bced1089397ef8b36a4252f720207ae3d41a6eb557", "1.12.0"},
        {"f162a419887374028103e097dc5679f97b3b22501fee667405a3bc965eeaa3f2", "1.11.2"},
    };
    for (size_t i = 0; i < sizeof(older) / sizeof(older[0]); ++i) {
        if (strcmp(hex, older[i].sha256) == 0) return older[i].version;
    }
    return NULL;
}

// package3 layout (fusee/build_package3.py): a content table of up to 30 entries at 0x40 (offset,
// size, name at +16); the KIPs back to back from 0x100000, 16-byte aligned with 0xCC between and
// after them, emummc first, then the stratosphere KIPs in table order; meta i at 0x400 (program
// id, offset from 0x100000, size, SHA-256) describes the i-th of them; fusee at 0x7C0000, zero
// padded to 0x20000.
#define KIP_START 0x100000
#define KIP_END 0x400000
#define FUSEE_AT 0x7C0000
#define FUSEE_MAX 0x20000
#define LOADER_ID "\x01\x00\x00\x00\x00\x00\x00\x01"   // 0x0100000000000001, little endian

static uint64_t kip_size(const uint8_t *k) { return 0x100+(uint64_t)get32(k+0x28)+get32(k+0x38)+get32(k+0x48); }
// The KIPs laid out as build_package3.py lays them out, into a 0x300000 region.
static bool lay_out(uint8_t *region,uint32_t count,const uint8_t *const *kip,const uint32_t *len,uint32_t *at) {
    memset(region,0xcc,KIP_END-KIP_START);
    uint32_t o=KIP_START;
    for (uint32_t i=0;i<count;++i) {
        if (len[i]>KIP_END-o) return false;
        at[i]=o; memcpy(region+o-KIP_START,kip[i],len[i]); o=(o+len[i]+15)&~15u;
    }
    return true;
}
// A replacement KIP keeps the header fields and capabilities of the one it replaces; only its
// segments may change.
static bool same_kip(const uint8_t *old,const uint8_t *k,size_t n) {
    return n>=0x100 && n<=0x100000 && kip_size(k)==n && !memcmp(old,k,0x20) && !memcmp(old+0x80,k+0x80,0x80);
}

// stock: the official package, matched by hash. Not stock: an older OpenPak package, whose layout
// is still checked in full below; the caller compares the result with what a build makes.
static bool package_build(uint8_t *p, size_t size, const uint8_t *kip, size_t n,
                          const uint8_t *loader, size_t ln, const uint8_t *fusee, size_t fn, bool stock) {
    // Exact release match prevents altering an unsupported or independently modified boot image.
    if (size!=PACKAGE_SIZE || (stock && !fingerprint(p,size,STOCK_SHA256))) return false;
    if (n<0x100 || n>0x100000 || memcmp(kip,"KIP1ams.mitm",12)) return false;
    if (!loader!=!fusee) return false;
    if (loader && (ln<0x100 || memcmp(loader,"KIP1Loader\0\0\0\0\0\0",16) || memcmp(loader+0x10,LOADER_ID,8))) return false;
    if (fusee && (fn<0x100 || fn>FUSEE_MAX)) return false;
    uint32_t count=get32(p+0x30), kips=get32(p+0x10), fh=0, found=0;
    if (count>30 || kips>15) return false;
    uint32_t h[16]={0}, at[16], len[16]; const uint8_t *data[16];
    for (uint32_t i=0,k=0;i<count;++i) {
        uint32_t e=0x40+i*32, off=get32(p+e), sz=get32(p+e+4);
        if (!memcmp(p+e+16,"fusee\0",6)) fh=e;
        if (off<KIP_START || off>=KIP_END) continue;
        if (k>kips || sz<0x100 || sz>KIP_END-off) return false;
        h[k]=e; data[k]=p+off; len[k++]=sz;
    }
    if (!h[0] || memcmp(p+h[0]+16,"emummc\0",7)) return false;
    for (uint32_t i=0;i<=kips;++i) {
        uint32_t m=0x400+i*48, rel=get32(p+m+8);
        if (!h[i] || rel!=get32(p+h[i])-KIP_START || get32(p+m+12)!=len[i] || memcmp(p+m,data[i]+0x10,8)) return false;
        uint8_t digest[32]; hash(digest,data[i],len[i]);
        if (memcmp(digest,p+m+16,32)) return false;
    }
    // fusee.bin opens with the loader stub's fixed entry code; the first 0x40 bytes identify it.
    if (fusee && (!fh || get32(p+fh)!=FUSEE_AT || get32(p+fh+4)>FUSEE_MAX || memcmp(p+FUSEE_AT,fusee,0x40))) return false;
    if (fusee) for (uint32_t i=get32(p+fh+4);i<FUSEE_MAX;++i) if (p[FUSEE_AT+i]) return false;
    uint8_t *region=malloc(KIP_END-KIP_START); if (!region) return false;
    // The package must already be laid out this way, so that repacking it moves nothing but
    // what was replaced.
    bool ok=lay_out(region,kips+1,data,len,at) && !memcmp(region,p+KIP_START,KIP_END-KIP_START);
    for (uint32_t i=1;ok && i<=kips;++i) {
        if (!memcmp(p+h[i]+16,"ams_mitm\0",9)) { ok=same_kip(data[i],kip,n); data[i]=kip; len[i]=n; found|=1; }
        else if (loader && !memcmp(p+h[i]+16,"Loader\0",7)) { ok=same_kip(data[i],loader,ln); data[i]=loader; len[i]=ln; found|=2; }
    }
    // Loader is not the last KIP and the new one is larger, so everything after it moves.
    ok=ok && found==(loader?3u:1u) && lay_out(region,kips+1,data,len,at);
    if (ok) {
        for (uint32_t i=0;i<=kips;++i) {
            uint32_t m=0x400+i*48;
            put32(p+h[i],at[i]); put32(p+h[i]+4,len[i]);
            put32(p+m+8,at[i]-KIP_START); put32(p+m+12,len[i]); hash(p+m+16,region+at[i]-KIP_START,len[i]);
        }
        memcpy(p+KIP_START,region,KIP_END-KIP_START);
        if (fusee) { memcpy(p+FUSEE_AT,fusee,fn); memset(p+FUSEE_AT+fn,0,FUSEE_MAX-fn); put32(p+fh+4,fn); }
    }
    free(region); return ok;
}

bool openpak_package_build(uint8_t *p, size_t size, const uint8_t *kip, size_t n,
                           const uint8_t *loader, size_t ln, const uint8_t *fusee, size_t fn) {
    return package_build(p,size,kip,n,loader,ln,fusee,fn,true);
}

bool openpak_store_replace(const uint8_t *s, size_t size, const uint8_t *ca,
                          size_t ca_size, uint8_t **out, size_t *out_size) {
    if (size<8 || size>2*1024*1024 || !ca_size || ca_size>65536 || get32(s)!=0x546c7373) return false;
    uint32_t count=get32(s+4), target=0;
    if (count>(size-8)/16) return false;
    for (uint32_t i=0;i<count;++i) {
        uint32_t pos=8+i*16, id=get32(s+pos), len=get32(s+pos+8), off=get32(s+pos+12);
        if (off<count*16 || off>size-8 || len>size-8-off) return false;
        for (uint32_t j=0;j<i;++j) if (get32(s+8+j*16)==id) return false;
        if (id==1033) { if (get32(s+pos+4)!=1) return false; target=pos; }
    }
    if (!target) return false;
    size_t end=(size+3)&~(size_t)3;
    uint8_t *b=calloc(1,end+ca_size); if (!b) return false;
    memcpy(b,s,size); put32(b+target+8,ca_size); put32(b+target+12,end-8);
    memcpy(b+end,ca,ca_size); *out=b; *out_size=end+ca_size; return true;
}

// True when entry 1033 of a store already carries this CA: the file read back through LayeredFS
// is an OpenPak overlay, to be kept as it is rather than patched a second time.
bool openpak_store_is_ours(const uint8_t *s, size_t size, const uint8_t *ca, size_t ca_size) {
    if (size<8 || get32(s)!=0x546c7373) return false;
    uint32_t count=get32(s+4);
    if (count>(size-8)/16) return false;
    for (uint32_t i=0;i<count;++i) {
        uint32_t pos=8+i*16, id=get32(s+pos), len=get32(s+pos+8), off=get32(s+pos+12);
        if (id!=1033) continue;
        return len==ca_size && off<=size-8 && len<=size-8-off && !memcmp(s+8+off,ca,len);
    }
    return false;
}

// Change only standard package3/fss0 values. All other lines, including autoboot,
// retain their original bytes. The active package can stay open throughout setup.
bool openpak_boot_build(const uint8_t *source, size_t size, uint8_t **out, size_t *out_size) {
    if (!size || size > 65536 || memchr(source, 0, size)) return false;
    uint8_t *result = malloc(size * 2 + 16);
    if (!result) return false;
    size_t used = 0, changed = 0;
    for (size_t begin = 0; begin < size;) {
        size_t end = begin;
        while (end < size && source[end] != '\n') ++end;
        size_t next = end < size ? end + 1 : end;
        size_t key = begin;
        while (key < end && (source[key] == ' ' || source[key] == '\t')) ++key;
        size_t equals = key;
        while (equals < end && source[equals] != '=') ++equals;
        size_t key_end = equals;
        while (key_end > key && (source[key_end-1] == ' ' || source[key_end-1] == '\t')) --key_end;
        size_t value = equals < end ? equals + 1 : end;
        while (value < end && (source[value] == ' ' || source[value] == '\t')) ++value;
        size_t value_end = end;
        while (value_end > value && (source[value_end-1] == ' ' || source[value_end-1] == '\t' || source[value_end-1] == '\r')) --value_end;
        bool match = key_end-key == 4 && (!memcmp(source+key,"pkg3",4) || !memcmp(source+key,"fss0",4)) &&
                     boot_package_path(source+value,value_end-value,false);
        size_t prefix_end = match ? value_end : next;
        memcpy(result+used,source+begin,prefix_end-begin); used += prefix_end-begin;
        if (match) {
            memcpy(result+used,"-openpak",8); used += 8;
            memcpy(result+used,source+value_end,next-value_end); used += next-value_end;
            ++changed;
        }
        begin = next;
    }
    if (!changed || used > 65536) { free(result); return false; }
    *out = result; *out_size = used; return true;
}

#ifdef OQB_UPDATER
static void path(char out[512],const char *p) { snprintf(out,512,"%s%s",openpak_root,oqb_lado(p)); }
#else
static void path(char out[512],const char *p) { snprintf(out,512,"%s%s",openpak_root,p); }
#endif
static bool exists(const char *p) { char full[512]; path(full,p); struct stat st; return stat(full,&st)==0; }
static bool dir_nonempty(const char *p) {
    char full[512]; path(full,p);
    DIR *d = opendir(full);
    if (!d) return false;
    bool found = false;
    for (struct dirent *e; !found && (e = readdir(d));) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) found = true;
    }
    closedir(d);
    return found;
}
static bool erase(const char *p) { char full[512]; path(full,p); return remove(full)==0 || errno==ENOENT; }
static bool move(const char *a,const char *b) { char x[512],y[512];path(x,a);path(y,b);return rename(x,y)==0; }
static uint8_t *read_file(const char *p,size_t *size,bool asset) {
    char full[512]; if (asset) snprintf(full,sizeof(full),"%s",p); else path(full,p);
    FILE *f=fopen(full,"rb"); if (!f) return NULL;
    if (fseek(f,0,SEEK_END)) { fclose(f);return NULL; }
    long n=ftell(f); if(n<0 || n>16*1024*1024 || fseek(f,0,SEEK_SET)) { fclose(f);return NULL; }
    uint8_t *b=malloc(n?n:1); if(!b) { fclose(f);return NULL; }
    bool ok=fread(b,1,n,f)==(size_t)n && !ferror(f); fclose(f);
    if(!ok) { free(b);return NULL; } *size=n;return b;
}
static bool same_file(const char *p,const void *data,size_t n) {
    char full[512];path(full,p);FILE *f=fopen(full,"rb");if(!f)return false;
    const uint8_t *expected=data;uint8_t buffer[4096];size_t offset=0;bool ok=true;
    while(offset<n) {
        size_t count=n-offset;if(count>sizeof(buffer))count=sizeof(buffer);
        if(fread(buffer,1,count,f)!=count || memcmp(buffer,expected+offset,count)) { ok=false;break; }
        offset+=count;
    }
    if(ok && (fgetc(f)!=EOF || ferror(f)))ok=false;
    if(fclose(f))ok=false;
    return ok;
}

static bool write_file(const char *p,const void *data,size_t n) {
    char full[512];path(full,p);
    for(char *c=full+1;*c;++c) if(*c=='/') { *c=0;mkdir(full,0777);*c='/'; }
    FILE *f=fopen(full,"wb");if(!f)return false;
    bool ok=fwrite(data,1,n,f)==n; if(fflush(f))ok=false;if(fclose(f))ok=false;
    return ok && same_file(p,data,n);
}
static bool recover_file(const char *p) {
    char previous[480];snprintf(previous,sizeof(previous),"%s.openpak-previous",p);
    return exists(p) || !exists(previous) || move(previous,p);
}
static bool replace_file(const char *p,const void *data,size_t n) {
    if (same_file(p,data,n)) return true;
    char temp[480],previous[480];snprintf(temp,sizeof(temp),"%s.openpak-new",p);snprintf(previous,sizeof(previous),"%s.openpak-previous",p);
    // Recover an interrupted activation before starting another one.
    if(exists(previous)) {
        if(!exists(p)) { if(!move(previous,p))return false; }
        else if(!erase(previous))return false;
    }
    if(!write_file(temp,data,n))return false;
    bool had=exists(p);if(had && !move(p,previous))return false;
    if(!move(temp,p)) { if(had)move(previous,p);return false; }
    if(!same_file(p,data,n))return false;
    return erase(previous);
}
static bool backup(const char *p,const char *saved,const char *absent) {
    if(exists(saved)||exists(absent))return true;
    if(!exists(p))return write_file(absent,"",0);
    size_t n=0;uint8_t *b=read_file(p,&n,false);if(!b)return false;
    bool ok=write_file(saved,b,n);free(b);return ok;
}
static bool restore(const char *p,const char *saved,const char *absent) {
    if(exists(saved)) {
        size_t n=0;uint8_t *b=read_file(saved,&n,false);if(!b)return false;
        bool ok=replace_file(p,b,n);free(b);return ok;
    }
    return !exists(absent) || erase(p);
}

static uint8_t *system_store(size_t *size) {
#ifdef OPENPAK_HOST_TEST
    return read_file(STATE "/source.bdf",size,false);
#else
    // The file as the ssl service reads it: 127 entries on 22.5.0, original layout. The live list
    // below (sslGetCertificates) exposes only 63 of them and re-lays the file out; it stays as the
    // fallback. LayeredFS applies to this mount too, so an active overlay comes back unchanged and
    // the caller keeps it (openpak_store_is_ours) instead of appending the CA again.
    if(R_SUCCEEDED(romfsMountFromDataArchive(0x0100000000000800ULL,NcmStorageId_BuiltInSystem,"certstore"))) {
        uint8_t *file=read_file("certstore:/ssl_TrustedCerts.bdf",size,true);
        romfsUnmount("certstore");
        if(file && *size>=8 && get32(file)==0x546c7373)return file;
        free(file);
    }
    if(R_FAILED(sslInitialize(1)))return NULL;
    u32 id=SslCaCertificateId_All,n=0,total=0;
    Result rc=sslGetCertificateBufSize(&id,1,&n);
    void *raw=NULL;uint8_t *b=NULL;
    if(R_SUCCEEDED(rc) && n && n<=2*1024*1024) {
        raw=calloc(1,n);
        if(raw)rc=sslGetCertificates(raw,n,&id,1,&total);
        if(raw && R_SUCCEEDED(rc) && total && total<=n/sizeof(SslBuiltInCertificateInfo)) {
            SslBuiltInCertificateInfo *info=raw;size_t bytes=8+total*16;bool ok=true;
            for(u32 i=0;i<total;++i) {
                uintptr_t off=(uintptr_t)info[i].cert_data-(uintptr_t)raw;
                if(info[i].cert_size && (off>n || info[i].cert_size>n-off)) { ok=false;break; }
                bytes+=(info[i].cert_size+3)&~(size_t)3;
            }
            if(ok && bytes<=2*1024*1024) b=calloc(1,bytes);
            if(b) {
                put32(b,0x546c7373);put32(b+4,total);size_t off=total*16;
                for(u32 i=0;i<total;++i) {
                    uint8_t *e=b+8+i*16;put32(e,info[i].cert_id);put32(e+4,info[i].status);
                    put32(e+8,info[i].cert_size);put32(e+12,off);
                    if(info[i].cert_size)memcpy(b+8+off,info[i].cert_data,info[i].cert_size);
                    off+=(info[i].cert_size+3)&~(size_t)3;
                }
                *size=bytes;
            }
        }
    }
    free(raw);sslExit();return b;
#endif
}

static uint8_t *system_package2(size_t *size) {
#ifdef OPENPAK_HOST_TEST
    return read_file(STATE "/package2",size,false);
#else
    static const u64 ids[]={0x0100000000000819ULL,0x010000000000081bULL};
    for(size_t i=0;i<sizeof(ids)/sizeof(ids[0]);++i) {
        if(R_SUCCEEDED(romfsMountFromDataArchive(ids[i],NcmStorageId_BuiltInSystem,"pkg2"))) {
            uint8_t *file=read_file("pkg2:/nx/package2",size,true);
            romfsUnmount("pkg2");
            if(file && *size>=0x200)return file;
            free(file);
        }
    }
    return NULL;
#endif
}

static bool managed_or_original(const char *p,const char *managed,const char *original,const char *absent);

// An overlay carrying our CA in slot 1033 is ours whatever its layout: one an older build wrote
// from the live certificate list (63 of the 127 entries, re-laid out), or the same file read back
// through LayeredFS. Re-applying OpenPak may overwrite it. A file that is not there has nothing
// to preserve either. Only a store somebody else put here is kept, and refused.
bool openpak_store_file_is_ours(void) {
    if(!exists(STORE))return true;
    size_t n=0,cn=0;bool ours=false;
    uint8_t *b=read_file(STORE,&n,false),*ca=read_file(ASSET "ca.der",&cn,true);
    if(b&&ca)ours=openpak_store_is_ours(b,n,ca,cn);
    free(b);free(ca);return ours;
}


static bool pem_valid(const uint8_t *b,size_t n,const char *prefix) {
    size_t pl=strlen(prefix);
    return b && n>=pl && n<=CLIENT_PEM_MAX && !memcmp(b,prefix,pl);
}

#ifdef OPENPAK_INSPECTOR
static bool client_cert_generate(uint8_t **cert_out,size_t *cert_n,uint8_t **key_out,size_t *key_n) {
    (void)cert_out;(void)cert_n;(void)key_out;(void)key_n;
    return false;
}
#elif defined(OPENPAK_HOST_TEST)
static bool client_cert_generate(uint8_t **cert_out,size_t *cert_n,uint8_t **key_out,size_t *key_n) {
    bool ok=false;
    EVP_PKEY *pkey=EVP_RSA_gen(2048);
    X509 *x=X509_new();
    BIO *cbio=BIO_new(BIO_s_mem()),*kbio=BIO_new(BIO_s_mem());
    uint8_t rnd[16];
    if(!pkey || !x || !cbio || !kbio || RAND_bytes(rnd,sizeof(rnd))!=1)goto done;
    uint64_t serial=0;
    for(int i=0;i<8;++i)serial=(serial<<8)|rnd[i];
    serial&=0x7fffffffffffffffULL;
    if(!serial)serial=1;
    char cn[48];
    snprintf(cn,sizeof(cn),"OpenPak-Device-%02x%02x%02x%02x%02x%02x%02x%02x",
             rnd[8],rnd[9],rnd[10],rnd[11],rnd[12],rnd[13],rnd[14],rnd[15]);
    if(X509_set_version(x,2)!=1 || ASN1_INTEGER_set_uint64(X509_get_serialNumber(x),serial)!=1)goto done;
    if(ASN1_TIME_set_string_X509(X509_getm_notBefore(x),"20200101000000Z")!=1 ||
       ASN1_TIME_set_string_X509(X509_getm_notAfter(x),"20991231235959Z")!=1)goto done;
    X509_NAME *name=X509_NAME_new();
    if(!name ||
       X509_NAME_add_entry_by_txt(name,"O",MBSTRING_ASC,(const unsigned char *)"OpenPak",-1,-1,0)!=1 ||
       X509_NAME_add_entry_by_txt(name,"CN",MBSTRING_ASC,(const unsigned char *)cn,-1,-1,0)!=1 ||
       X509_set_subject_name(x,name)!=1 || X509_set_issuer_name(x,name)!=1 || X509_set_pubkey(x,pkey)!=1) {
        X509_NAME_free(name);goto done;
    }
    X509_NAME_free(name);
    if(X509_sign(x,pkey,EVP_sha256())<=0)goto done;
    if(PEM_write_bio_X509(cbio,x)!=1 || PEM_write_bio_PrivateKey(kbio,pkey,NULL,NULL,0,NULL,NULL)!=1)goto done;
    char *cp=NULL,*kp=NULL;
    long cl=BIO_get_mem_data(cbio,&cp),kl=BIO_get_mem_data(kbio,&kp);
    if(cl<=0 || kl<=0 || cl>CLIENT_PEM_MAX || kl>CLIENT_PEM_MAX)goto done;
    uint8_t *cb=malloc((size_t)cl),*kb=malloc((size_t)kl);
    if(!cb || !kb) { free(cb);free(kb);goto done; }
    memcpy(cb,cp,(size_t)cl);memcpy(kb,kp,(size_t)kl);
    *cert_out=cb;*cert_n=(size_t)cl;*key_out=kb;*key_n=(size_t)kl;
    ok=true;
done:
    BIO_free(cbio);BIO_free(kbio);X509_free(x);EVP_PKEY_free(pkey);
    return ok;
}
#else
static int switch_csrng_entropy(void *ctx,unsigned char *output,size_t len) {
    bool *ready=(bool *)ctx;
    if(!ready || !*ready || R_FAILED(csrngGetRandomBytes(output,len)))return -1;
    return 0;
}

static bool client_cert_generate(uint8_t **cert_out,size_t *cert_n,uint8_t **key_out,size_t *key_n) {
    bool ok=false,csrng_ready=R_SUCCEEDED(csrngInitialize());
    mbedtls_ctr_drbg_context drbg;
    mbedtls_pk_context pk;
    mbedtls_x509write_cert crt;
    mbedtls_mpi serial;
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_pk_init(&pk);
    mbedtls_x509write_crt_init(&crt);
    mbedtls_mpi_init(&serial);
    uint8_t *cb=calloc(1,CLIENT_PEM_MAX),*kb=calloc(1,CLIENT_PEM_MAX);
    uint8_t rnd[16];
    if(!csrng_ready || !cb || !kb)goto done;
    if(mbedtls_ctr_drbg_seed(&drbg,switch_csrng_entropy,&csrng_ready,
                             (const unsigned char *)"openpak-ssl-pki",15)!=0)goto done;
    if(mbedtls_ctr_drbg_random(&drbg,rnd,sizeof(rnd))!=0)goto done;
    rnd[0]&=0x7f;if(!rnd[0])rnd[0]=1;
    if(mbedtls_mpi_read_binary(&serial,rnd,8)!=0)goto done;
    if(mbedtls_pk_setup(&pk,mbedtls_pk_info_from_type(MBEDTLS_PK_RSA))!=0)goto done;
    if(mbedtls_rsa_gen_key(mbedtls_pk_rsa(pk),mbedtls_ctr_drbg_random,&drbg,2048,65537)!=0)goto done;
    char dn[96];
    snprintf(dn,sizeof(dn),"CN=OpenPak-Device-%02x%02x%02x%02x%02x%02x%02x%02x,O=OpenPak",
             rnd[8],rnd[9],rnd[10],rnd[11],rnd[12],rnd[13],rnd[14],rnd[15]);
    mbedtls_x509write_crt_set_version(&crt,MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt,&pk);
    mbedtls_x509write_crt_set_issuer_key(&crt,&pk);
    if(mbedtls_x509write_crt_set_subject_name(&crt,dn)!=0 ||
       mbedtls_x509write_crt_set_issuer_name(&crt,dn)!=0 ||
       mbedtls_x509write_crt_set_serial(&crt,&serial)!=0 ||
       mbedtls_x509write_crt_set_validity(&crt,"20200101000000","20991231235959")!=0 ||
       mbedtls_x509write_crt_set_basic_constraints(&crt,0,-1)!=0 ||
       mbedtls_x509write_crt_set_key_usage(&crt,MBEDTLS_X509_KU_DIGITAL_SIGNATURE|MBEDTLS_X509_KU_KEY_ENCIPHERMENT)!=0)goto done;
    if(mbedtls_x509write_crt_pem(&crt,cb,CLIENT_PEM_MAX,mbedtls_ctr_drbg_random,&drbg)!=0)goto done;
    if(mbedtls_pk_write_key_pem(&pk,kb,CLIENT_PEM_MAX)!=0)goto done;
    size_t cl=strlen((const char *)cb),kl=strlen((const char *)kb);
    if(!cl || !kl || cl>=CLIENT_PEM_MAX || kl>=CLIENT_PEM_MAX)goto done;
    *cert_out=cb;*cert_n=cl;*key_out=kb;*key_n=kl;
    cb=NULL;kb=NULL;ok=true;
done:
    if(cb) { memset(cb,0,CLIENT_PEM_MAX);free(cb); }
    if(kb) { memset(kb,0,CLIENT_PEM_MAX);free(kb); }
    mbedtls_mpi_free(&serial);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    mbedtls_ctr_drbg_free(&drbg);
    if(csrng_ready)csrngExit();
    return ok;
}
#endif

#ifdef OPENPAK_HOST_TEST
uint64_t openpak_test_device_id=0x1122334455667788ULL;
static bool console_device_id(uint64_t *out) {
    if(!openpak_test_device_id)return false;
    *out=openpak_test_device_id;
    return true;
}
#elif defined(OPENPAK_INSPECTOR)
static bool console_device_id(uint64_t *out) { (void)out; return false; }
#else
static bool console_device_id(uint64_t *out) {
    u64 v=0;
    if(R_FAILED(splInitialize()))return false;
    Result rc=splGetConfig(SplConfigItem_DeviceId,&v);
    splExit();
    if(R_FAILED(rc) || !v)return false;
    *out=(uint64_t)v;
    return true;
}
#endif

// Bind the saved fallback cert to this console's hardware ECID via a salted SHA-256 tag
// (never writing the raw ECID to SD). If an SD pack copies ssl_client.pem from another
// Switch, the tag is missing or mismatched and client_cert_install regenerates a unique cert.
static bool client_cert_bind_tag(uint64_t dev_id,const uint8_t *cert,size_t cn,char out[65]) {
    static const char prefix[]="openpak-cert-bind:";
    const size_t pl=sizeof(prefix)-1;
    if(!cert || !cn || cn>CLIENT_PEM_MAX)return false;
    uint8_t *buf=malloc(pl+8+cn);
    if(!buf)return false;
    memcpy(buf,prefix,pl);
    for(int i=0;i<8;++i)buf[pl+i]=(uint8_t)(dev_id>>(i*8));
    memcpy(buf+pl+8,cert,cn);
    uint8_t digest[32];
    hash(digest,buf,pl+8+cn);
    memset(buf,0,pl+8+cn);
    free(buf);
    for(int i=0;i<32;++i)snprintf(out+i*2,3,"%02x",digest[i]);
    out[64]=0;
    return true;
}

// Per-console fallback client certificate for ssl_mitm when PRODINFO is blanked or rebuilt.
// Generated once and persisted under /switch/openpak/system so DauthID stays stable across
// Nintendo <-> OpenPak switches; bound to this console's hardware ECID so a certificate
// copied from another SD card or third-party pack is never reused. Only the active copy
// under /atmosphere/config/openpak is removed when returning to Nintendo.
static bool client_cert_install(void) {
    if(!recover_file(CLIENT_CERT_SAVED) || !recover_file(CLIENT_KEY_SAVED) ||
       !recover_file(CLIENT_CERT_BIND) ||
       !recover_file(CLIENT_CERT_LIVE) || !recover_file(CLIENT_KEY_LIVE))return false;
    uint64_t dev_id=0;
    bool have_dev_id=console_device_id(&dev_id);
    size_t cn=0,kn=0;
    uint8_t *cert=read_file(CLIENT_CERT_SAVED,&cn,false);
    uint8_t *key=read_file(CLIENT_KEY_SAVED,&kn,false);
    bool have=pem_valid(cert,cn,"-----BEGIN CERTIFICATE-----") &&
              (pem_valid(key,kn,"-----BEGIN PRIVATE KEY-----") || pem_valid(key,kn,"-----BEGIN RSA PRIVATE KEY-----"));
    if(have && have_dev_id) {
        char want[65];
        size_t bn=0;
        uint8_t *bind=read_file(CLIENT_CERT_BIND,&bn,false);
#ifdef OQB_UPDATER
        /* OQB: sin la marca, el certificado es de una versión anterior de esta app, que lo creó en
           esta consola (nuestros packs no traen ninguno). Se marca y se sigue usando: uno nuevo
           sería otra identidad ante OpenPak. Si la marca es de otra consola, sí se cambia. */
        if(!bind && client_cert_bind_tag(dev_id,cert,cn,want))replace_file(CLIENT_CERT_BIND,want,64);
        else
#endif
        if(!bind || bn!=64 || !client_cert_bind_tag(dev_id,cert,cn,want) || memcmp(bind,want,64)!=0) {
            have=false;
        }
        free(bind);
    }
    if(!have) {
        if(key)memset(key,0,kn);
        free(cert);free(key);cert=NULL;key=NULL;cn=0;kn=0;
        if(!client_cert_generate(&cert,&cn,&key,&kn))return false;
        if(!replace_file(CLIENT_CERT_SAVED,cert,cn) || !replace_file(CLIENT_KEY_SAVED,key,kn)) {
            memset(key,0,kn);free(cert);free(key);return false;
        }
        if(have_dev_id) {
            char tag[65];
            if(!client_cert_bind_tag(dev_id,cert,cn,tag) || !replace_file(CLIENT_CERT_BIND,tag,64)) {
                memset(key,0,kn);free(cert);free(key);return false;
            }
        }
    }
    bool ok=replace_file(CLIENT_CERT_LIVE,cert,cn) && replace_file(CLIENT_KEY_LIVE,key,kn);
    if(key)memset(key,0,kn);
    free(cert);free(key);
    return ok;
}

static bool client_cert_remove(void) {
    return erase(CLIENT_CERT_LIVE) && erase(CLIENT_KEY_LIVE) &&
           erase(CLIENT_CERT_DER) && erase(CLIENT_KEY_DER) && erase(CLIENT_CERT_P12);
}

static uint32_t qlaunch_brand_crc32(const uint8_t *data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

// Stage both files together, outside the live GameShare override. Never merge
// with an existing title, even a manually installed copy of the same version.
#define REWARDS_DIR "/atmosphere/contents/0100000000001048"
#define REWARDS_STAGE STATE "/rewards-stage"
#define REWARDS_MARK "/openpak-rewards.managed"
#define REWARDS_ID "OpenPak Rewards v0.2.0\n"
static const struct { const char *asset, *file, *digest; } rewards_files[] = {
    { ASSET "system/openpak-rewards.nsp", "/exefs.nsp",
      "81a39283aa060129434eb69ab5f696a9e136edc62399c641e369dde0e878691e" },
    { ASSET "system/openpak-rewards-romfs.bin", "/romfs.bin",
      "ecd65fb54abd04ca0bf13d334a821e7472b8ecc748534f375ed9ed278427b6cb" },
};

#ifdef OQB_UPDATER
/* OQB: en la Switch remove() no borra carpetas. Una vacía que quedó a medias también se quita:
   sin su marca, la instalación siguiente se detendría. */
static bool rewards_erase_dir(const char *p) { char full[512]; path(full,p); return rmdir(full)==0 || errno==ENOENT; }
#else
#define rewards_erase_dir erase
#endif
static bool rewards_clean_stage(void) {
    if (!exists(REWARDS_STAGE)) return true;
#ifdef OQB_UPDATER
    if (rewards_erase_dir(REWARDS_STAGE)) return true;
#endif
    if (!same_file(REWARDS_STAGE REWARDS_MARK,REWARDS_ID,sizeof(REWARDS_ID)-1)) return false;
    return erase(REWARDS_STAGE "/exefs.nsp") && erase(REWARDS_STAGE "/romfs.bin") &&
           erase(REWARDS_STAGE REWARDS_MARK) && rewards_erase_dir(REWARDS_STAGE);
}

#ifdef OPENPAK_HOST_TEST
#define REWARDS_SCOPE
#else
#define REWARDS_SCOPE static
#endif
REWARDS_SCOPE bool rewards_install(void) {
    if (exists(REWARDS_DIR)) return true;
    if (!rewards_clean_stage() ||
        !write_file(REWARDS_STAGE REWARDS_MARK,REWARDS_ID,sizeof(REWARDS_ID)-1)) return false;
    for (size_t i=0;i<sizeof(rewards_files)/sizeof(rewards_files[0]);i++) {
        char dest[256]; size_t n=0;
        snprintf(dest,sizeof(dest),REWARDS_STAGE "%s",rewards_files[i].file);
        uint8_t *data=read_file(rewards_files[i].asset,&n,true);
        bool ok=data && fingerprint(data,n,rewards_files[i].digest) && write_file(dest,data,n);
        free(data);
        if (!ok) { rewards_clean_stage(); return false; }
    }
#ifdef OQB_UPDATER
    char parent[512];path(parent,REWARDS_DIR);*strrchr(parent,'/')='\0';   // contents_emummc o contents_sysmmc
#else
    char parent[512];path(parent,"/atmosphere/contents");
#endif
    if ((mkdir(parent,0777) && errno!=EEXIST) || exists(REWARDS_DIR) ||
        !move(REWARDS_STAGE,REWARDS_DIR)) {
        rewards_clean_stage();
        return false;
    }
    return true;
}

REWARDS_SCOPE bool rewards_remove(void) {
    if (!same_file(REWARDS_DIR REWARDS_MARK,REWARDS_ID,sizeof(REWARDS_ID)-1)) return true;
    for (size_t i=0;i<sizeof(rewards_files)/sizeof(rewards_files[0]);i++) {
        char file[256];size_t n=0;
        snprintf(file,sizeof(file),REWARDS_DIR "%s",rewards_files[i].file);
        uint8_t *data=read_file(file,&n,false);
        if (!data) return false;
        bool ours=fingerprint(data,n,rewards_files[i].digest);
        free(data);
        if (!ours) return true;
    }
    char full[512];path(full,REWARDS_DIR);
    DIR *dir=opendir(full);
    if (!dir) return false;
    bool extra=false;
    errno=0;
    for (struct dirent *e; (e=readdir(dir));) {
        const char *s=e->d_name;
        if (strcmp(s,".") && strcmp(s,"..") && strcmp(s,REWARDS_MARK+1) &&
            strcmp(s,"exefs.nsp") && strcmp(s,"romfs.bin")) { extra=true; break; }
    }
    bool ok=!errno;
    closedir(dir);
    if (extra || !ok) return extra;
    return !exists(REWARDS_STAGE) && move(REWARDS_DIR,REWARDS_STAGE) && rewards_clean_stage();
}

static bool qlaunch_brand_remove(void);

static bool qlaunch_brand_install_theme(int theme) {
    if (theme == OPENPAK_HOME_THEME_STOCK) {
        return qlaunch_brand_remove();
    }
    if (!recover_file(QLAUNCH_BRAND_LIVE)) return false;
    size_t n = 0;
    uint8_t *blob = read_file(ASSET "qlaunch_brand.bin", &n, true);
    if (!blob) return false;
    bool ok = (n == QLAUNCH_BRAND_SIZE && !memcmp(blob, "OPQB", 4));
    if (ok && (theme == OPENPAK_HOME_THEME_MIDNIGHT || theme == OPENPAK_HOME_THEME_NEON)) {
        /* Offsets inside OPQB v4 (verified against qlaunch_brand_core.hpp):
         *   3216: lhub_bg_rgba[4]  (Community icon fill)
         *   3220: lhub_fx_rgba[4]  (Community accent)
         *   3224: lion_bg_rgba[4]  (eShop icon fill)
         *  49948: splay_fg_rgba[4] (Rewards icon foreground) */
        if (theme == OPENPAK_HOME_THEME_MIDNIGHT) {
            static const uint8_t lhub_bg[4]  = {  45,  58,  78, 255 };
            static const uint8_t lhub_fx[4]  = { 118, 178, 214, 255 };
            static const uint8_t lion_bg[4]  = {  56,  72,  96, 255 };
            static const uint8_t splay_fg[4] = { 148, 200, 228, 255 };
            memcpy(blob + 3216,  lhub_bg,  4);
            memcpy(blob + 3220,  lhub_fx,  4);
            memcpy(blob + 3224,  lion_bg,  4);
            memcpy(blob + 49948, splay_fg, 4);
        } else {
            static const uint8_t lhub_bg[4]  = {   0, 195, 255, 255 };
            static const uint8_t lhub_fx[4]  = { 255,  52, 168, 255 };
            static const uint8_t lion_bg[4]  = { 138,  66, 255, 255 };
            static const uint8_t splay_fg[4] = {   0, 232, 165, 255 };
            memcpy(blob + 3216,  lhub_bg,  4);
            memcpy(blob + 3220,  lhub_fx,  4);
            memcpy(blob + 3224,  lion_bg,  4);
            memcpy(blob + 49948, splay_fg, 4);
        }
        put32(blob + 12, qlaunch_brand_crc32(blob + 16, n - 16));
    }
    if (ok) ok = replace_file(QLAUNCH_BRAND_LIVE, blob, n);
    free(blob);
    return ok;
}

static bool qlaunch_brand_install(void) {
    openpak_home_settings hs;
    openpak_home_settings_load(&hs);
    return qlaunch_brand_install_theme(hs.home_theme);
}

static bool qlaunch_brand_remove(void) {
    if(!erase(QLAUNCH_BRAND_LIVE))return false;
    // Only clean up qlaunch's romfs_metadata.bin if no user LayeredFS theme/romfs exists there.
    if(!exists(QLAUNCH_ROMFS_DIR) && !exists(QLAUNCH_ROMFS_BIN)) {
        erase(QLAUNCH_META);
        char dir[512];path(dir,QLAUNCH_DIR);
        rmdir(dir);
    }
    if(!exists("/atmosphere/contents/010000000000100c/romfs") &&
       !exists("/atmosphere/contents/010000000000100c/romfs.bin")) {
        erase("/atmosphere/contents/010000000000100c/romfs_metadata.bin");
        char odir[512];path(odir,"/atmosphere/contents/010000000000100c");
        rmdir(odir);
    }
    return true;
}

// exosphere.ini's blank_prodinfo_emummc: kept for legacy v0.3.x upgrades. OpenPak v0.4.0+ leaves
// exosphere.ini untouched and uses ssl_mitm's per-console fallback certificate when blanked.
bool openpak_exosphere_blank(bool blank,char *err,int errlen) {
    static const char key[]="blank_prodinfo_emummc=";const size_t kl=sizeof(key)-1;
    const char want=blank?'1':'0';
    size_t n=0;uint8_t *b=read_file(EXOSPHERE,&n,false);
    if(!b && !blank)return true;                          // no file: exosphere defaults to 0
    uint8_t *out=malloc(n+64);if(!out) { free(b);snprintf(err,errlen,"out of memory");return false; }
    size_t o=0;long after_header=-1;bool seen=false,changed=false;
    for(size_t i=0;i<n;) {
        size_t e=i;while(e<n && b[e]!='\n')++e;size_t next=e<n?e+1:e;   // one line, newline included
        if(e-i>kl && !memcmp(b+i,key,kl)) {
            if(seen) { changed=true;i=next;continue; }    // a duplicate line: dropped
            memcpy(out+o,b+i,next-i);
            if(out[o+kl]!=want) { out[o+kl]=want;changed=true; }
            o+=next-i;seen=true;i=next;continue;
        }
        memcpy(out+o,b+i,next-i);o+=next-i;
        if(after_header<0 && e-i>=11 && !memcmp(b+i,"[exosphere]",11)) {
            if(out[o-1]!='\n')out[o++]='\n';
            after_header=(long)o;
        }
        i=next;
    }
    if(!seen) {                                           // key missing: add it under [exosphere]
        char line[40];int ll=snprintf(line,sizeof(line),"%s%c\n",key,want);
        if(after_header<0) {
            if(o && out[o-1]!='\n')out[o++]='\n';
            memcpy(out+o,"[exosphere]\n",12);o+=12;after_header=(long)o;
        }
        memmove(out+after_header+ll,out+after_header,o-(size_t)after_header);
        memcpy(out+after_header,line,(size_t)ll);o+=(size_t)ll;changed=true;
    }
    bool ok=true;
    if(changed) {
        if(b && !write_file(STATE "/exosphere.previous",b,n)) { snprintf(err,errlen,"Could not back up exosphere.ini");ok=false; }
        else if(!write_file(EXOSPHERE,out,o)) { snprintf(err,errlen,"Could not update exosphere.ini");ok=false; }
    }
    free(b);free(out);return ok;
}

// Save Data Cloud (docs/save-data-cloud.md): hekate swaps the FS key-seed-package key at boot from
// bootloader/patches.ini, for the launch entries that ask with kip1patch=openpak_ksp. patches.ini is
// written before an entry asks and cleaned only once none does: hekate stops at boot ("Failed to
// apply") when an entry asks for a set the file does not hold. hekate_ipl.ini's request rides in the
// managed boot entry, so selecting Nintendo restores it with the rest of boot.original.
// Apply by default. A dry run works it all out, logs it and writes nothing: either compile with
// -DOPENPAK_KSP_DRY_RUN=1 or put /switch/openpak/save-data-cloud.dry-run on the card to rehearse.
#ifndef OPENPAK_KSP_DRY_RUN
#define OPENPAK_KSP_DRY_RUN 0
#endif
#define KSP_DRY_NOTE "Save Data Cloud ran as a dry run, nothing written: /switch/openpak/system/save-data-cloud.log"
#define KSP_DRY_STOPPED "Save Data Cloud dry run stopped early, nothing written: /switch/openpak/system/save-data-cloud.log"
// Why this run is a dry run, or NULL when it writes.
static const char *ksp_dry(void) {
    return OPENPAK_KSP_DRY_RUN ? "this build" : exists(KSP_DRY_RUN) ? KSP_DRY_RUN : NULL;
}
static void ksp_dry_header(char *log,size_t len,const char *what,const char *dry) {
    if(dry)snprintf(log,len,"OpenPak Save Data Cloud: %s (dry run, set by %s; nothing written)\n",what,dry);
    else snprintf(log,len,"OpenPak Save Data Cloud: %s\n",what);
}
#ifdef OPENPAK_HOST_TEST
char openpak_test_firmware[16]="";     // the host test's console
bool openpak_test_emummc=true;
static void firmware(char *v,int n) { snprintf(v,n,"%s",openpak_test_firmware); }
static int on_emummc(void) { return openpak_test_emummc; }
#else
static void firmware(char *v,int n) { openpak_firmware_supported(v,n); }
// Exosphère's ExosphereEmummcType (spl config 65007): non-zero while this boot runs on emuMMC.
static int on_emummc(void) {
    u64 v=0;
    if(R_FAILED(splInitialize()))return -1;
    Result rc=splGetConfig((SplConfigItem)65007,&v);
    splExit();
    return R_SUCCEEDED(rc)?v!=0:-1;
}
#endif
int openpak_running_emummc(void) { return on_emummc(); }
bool openpak_emummc_configured(void) {
    size_t en=0;
    uint8_t *emu=read_file(EMUMMC_INI,&en,false);
    bool r=openpak_ksp_emummc_enabled(emu,en);
    free(emu);
    return r;
}
static char ksp_note[160];
const char *openpak_ksp_note(void) { return ksp_note; }

static openpak_boot_mode g_boot_mode = OPENPAK_BOOT_LAUNCH_ONLY;
static int g_boot_mmc = -1; // -1=auto from running system, 0=both, 1=emuMMC only, 2=sysMMC only
static char g_boot_note[192];

void openpak_set_boot_mode(openpak_boot_mode mode) { g_boot_mode = mode; }
openpak_boot_mode openpak_get_boot_mode(void) { return g_boot_mode; }
void openpak_set_boot_mmc(int target) { g_boot_mmc = target; }
const char *openpak_boot_note(void) { return g_boot_note; }

int openpak_saved_boot_mode(void) {
    size_t n = 0;
    uint8_t *b = read_file(BOOT_MODE_FILE, &n, false);
    if (!b) return -1;
    int mode = -1;
    if (n >= 8 && !memcmp(b, "autoboot", 8)) mode = OPENPAK_BOOT_AUTOBOOT;
    else if (n >= 6 && !memcmp(b, "launch", 6)) mode = OPENPAK_BOOT_LAUNCH_ONLY;
    else if (n >= 4 && !memcmp(b, "more", 4)) mode = OPENPAK_BOOT_MORE_CONFIGS;
    free(b);
    return mode;
}

#define KSP_LOG_SIZE 16384
static void ksp_describe(char *log,const char *file,const uint8_t *a,size_t an,const uint8_t *b,size_t bn) {
    size_t at=strlen(log);
    if(at+64>=KSP_LOG_SIZE)return;
    at+=snprintf(log+at,KSP_LOG_SIZE-at,"%s:\n",file);
    size_t w=openpak_ksp_describe(a,an,b,bn,log+at,KSP_LOG_SIZE-at);
    if(!w)snprintf(log+at,KSP_LOG_SIZE-at,"  (no change)\n");
}
// The log gets the reason; in a dry run the screen only says it was one and where the log is.
static void ksp_finish(char *log,const char *dry) {
    size_t at=strlen(log);
    snprintf(log+at,KSP_LOG_SIZE-at,"result: %s\n",ksp_note[0]?ksp_note:"done");
    write_file(KSP_LOG,log,strlen(log));
    free(log);
    if(dry && strcmp(ksp_note,KSP_DRY_NOTE))snprintf(ksp_note,sizeof(ksp_note),KSP_DRY_STOPPED);
}

// Enable: patches.ini gets OpenPak's [FS:…] sections. Returns true when patches.ini is active
// and boot entries may request kip1patch=openpak_ksp.
static bool ksp_install(const char *boot_entry_name) {
    char fw[32]="";firmware(fw,sizeof(fw));
    char *log=calloc(1,KSP_LOG_SIZE);if(!log) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud: out of memory.");return false; }
    const char *dry=ksp_dry();
    bool ok=false;
    int emummc=on_emummc();
    size_t en=0,pn=0,nn=0,rmod_n=0;
    uint8_t *emu=read_file(EMUMMC_INI,&en,false),*patches=NULL,*new_patches=NULL,*retail_mod=NULL;
    bool emu_enabled=openpak_ksp_emummc_enabled(emu,en);
    ksp_dry_header(log,KSP_LOG_SIZE,"enable",dry);
    size_t at=strlen(log);
    snprintf(log+at,KSP_LOG_SIZE-at,"firmware %s, running on %s, emuMMC/emummc.ini %s\n",
             fw[0]?fw:"unknown",emummc<0?"unknown":emummc?"emuMMC":"sysMMC",emu_enabled?"enabled":"disabled or absent");
    if(!openpak_ksp_firmware(fw)) {
        snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud needs firmware " OPENPAK_KSP_FIRMWARE "; this console runs %s.",fw[0]?fw:"another");
        goto done;
    }
    if(emummc<0) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not tell emuMMC from sysMMC.");goto done; }
    if(!recover_file(PATCHES)) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not recover patches.ini.");goto done; }
    bool present=exists(PATCHES);
    patches=present?read_file(PATCHES,&pn,false):NULL;
    if(present && !patches) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not read bootloader/patches.ini.");goto done; }
    retail_mod=exists(KSP_RETAIL_MODULUS)?read_file(KSP_RETAIL_MODULUS,&rmod_n,false):NULL;
    if(!retail_mod || rmod_n!=256) {
        free(retail_mod);retail_mod=NULL;rmod_n=0;
        size_t pkeys_n=0,pkg2_n=0;
        uint8_t *pkeys=exists(PROD_KEYS)?read_file(PROD_KEYS,&pkeys_n,false):NULL;
        if(!pkeys && exists(PROD_KEYS_ALT)) pkeys=read_file(PROD_KEYS_ALT,&pkeys_n,false);
        if(!pkeys) {
            snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: dump prod.keys with Lockpick_RCM to sdmc:/switch/prod.keys and re-apply.");
            goto done;
        }
        uint8_t *pkg2=system_package2(&pkg2_n);
        if(!pkg2) {
            free(pkeys);
            snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not read firmware package2 from NAND.");
            goto done;
        }
        uint8_t extracted[256];
        int ex=openpak_ksp_extract_modulus(pkg2,pkg2_n,pkeys,pkeys_n,extracted);
        free(pkg2);free(pkeys);
        if(ex==0) {
            retail_mod=malloc(256);
            if(!retail_mod) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud: out of memory.");goto done; }
            memcpy(retail_mod,extracted,256);rmod_n=256;
            size_t cur=strlen(log);
            snprintf(log+cur,KSP_LOG_SIZE-cur,"extracted FS KSP modulus from firmware package2\n");
            if(!dry) write_file(KSP_RETAIL_MODULUS,retail_mod,256);
        } else {
            snprintf(ksp_note,sizeof(ksp_note),
                     ex==-1?"Save Data Cloud not set up: update sdmc:/switch/prod.keys with current Lockpick_RCM and re-apply.":
                     ex==-2?"Save Data Cloud: out of memory.":
                     "Save Data Cloud not set up: could not extract FS modulus from firmware package2.");
            goto done;
        }
    }
    int p=openpak_ksp_patches_build(patches,pn,true,retail_mod,&new_patches,&nn);
    if(p<0) {
        snprintf(ksp_note,sizeof(ksp_note),p==-2?"Save Data Cloud: out of memory.":
                 "Save Data Cloud not set up: bootloader/patches.ini is not one OpenPak can edit; left as it is.");
        goto done;
    }
    ksp_describe(log,"bootloader/patches.ini",patches,pn,p?new_patches:patches,p?nn:pn);
    at=strlen(log);
    if(at+160<KSP_LOG_SIZE) {
        snprintf(log+at,KSP_LOG_SIZE-at,
                 "boot entry request:\n  + kip1patch=" OPENPAK_KSP_PATCH "\nboot entries asking for " OPENPAK_KSP_PATCH ": %s\n",
                 boot_entry_name?boot_entry_name:(emummc?"[OpenPak (emuMMC)]":"[OpenPak (sysMMC)]"));
    }
    if(dry) { snprintf(ksp_note,sizeof(ksp_note),KSP_DRY_NOTE);goto done; }
    if(p) {
        // The file as it was before this edit; no file: deleting ours later deletes the file.
        if(present?!write_file(KSP_PREVIOUS,patches,pn):!write_file(KSP_ABSENT,"",0)) {
            snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not back up patches.ini.");goto done;
        }
        if(!replace_file(PATCHES,new_patches,nn)) {
            snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud not set up: could not write bootloader/patches.ini.");goto done;
        }
    }
    ok=true;
done:
    ksp_finish(log,dry);
    free(emu);free(patches);free(new_patches);free(retail_mod);
    return ok;
}

// Nintendo: OpenPak's sections leave patches.ini, once neither hekate_ipl.ini nor openpak.ini asks for them.
static void ksp_remove(void) {
    if(!recover_file(PATCHES)) { snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud: could not recover patches.ini.");return; }
    size_t pn=0,nn=0,bn=0,on=0,xn=0;
    uint8_t *patches=read_file(PATCHES,&pn,false),*new_patches=NULL,*boot=NULL,*oini=NULL,*x=NULL;
    int p=patches?openpak_ksp_patches_build(patches,pn,false,NULL,&new_patches,&nn):0;
    if(!p) { free(patches);if(!exists(PATCHES))erase(KSP_ABSENT);return; }   // nothing of ours there
    char *log=calloc(1,KSP_LOG_SIZE);
    if(!log) { free(patches);free(new_patches);return; }
    const char *dry=ksp_dry();
    ksp_dry_header(log,KSP_LOG_SIZE,"remove",dry);
    if(p<0) {
        snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud: bootloader/patches.ini is not one OpenPak can edit; left as it is.");
        goto done;
    }
    ksp_describe(log,"bootloader/patches.ini",patches,pn,new_patches,nn);
    boot=read_file(BOOT,&bn,false);
    if(boot && openpak_ksp_boot_build(boot,bn,false,false,false,&x,&xn)!=0) {
        snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud kept: bootloader/hekate_ipl.ini still asks for " OPENPAK_KSP_PATCH ".");
        goto done;
    }
    free(x);x=NULL;xn=0;
    oini=read_file(OPENPAK_INI,&on,false);
    if(oini && openpak_ksp_boot_build(oini,on,false,false,false,&x,&xn)!=0) {
        snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud kept: bootloader/ini/openpak.ini still asks for " OPENPAK_KSP_PATCH ".");
        goto done;
    }
    if(dry) { snprintf(ksp_note,sizeof(ksp_note),KSP_DRY_NOTE);goto done; }
    if(!write_file(KSP_PREVIOUS,patches,pn) ||
       !(nn==0 && exists(KSP_ABSENT)?erase(PATCHES):replace_file(PATCHES,new_patches,nn))) {
        snprintf(ksp_note,sizeof(ksp_note),"Save Data Cloud: could not update bootloader/patches.ini.");
        goto done;
    }
    erase(KSP_ABSENT);
done:
    ksp_finish(log,dry);
    free(patches);free(new_patches);free(boot);free(oini);free(x);
}

// A package an earlier OpenPak build wrote from this same official package: rebuilding it with
// today's modules gives exactly today's package, so only ams_mitm, Loader and fusee differ.
// No hash list to extend with every release.
static bool package_is_ours(const char *file,const uint8_t *kip,size_t kn,const uint8_t *loader,size_t ln,
                            const uint8_t *fusee,size_t fn,const uint8_t *want,size_t wn) {
    size_t n=0;uint8_t *b=read_file(file,&n,false);if(!b)return false;
    bool ok=n==wn && package_build(b,n,kip,kn,loader,ln,fusee,fn,false) && !memcmp(b,want,wn);
    free(b);return ok;
}

// The packages earlier builds wrote. They are OpenPak's own, so a rebuild may replace them even
// across an Atmosphere base bump (package_is_ours() only matches packages built from the *current*
// official package3, so any shipped package3-openpak from a prior Atmosphere release must be
// listed here before bumping the base).
//
// 2: Atmosphere 1.11.2 — ams_mitm alone (v0.3.1-v0.3.14) or with store trust (v0.3.15-v0.3.17).
// 1: Atmosphere 1.12.0 — ams_mitm alone / without the fw 23 dns.mitm fix (v0.3.18-v0.3.19) or
//    with OpenPak's dns.mitm fix (v0.3.20-v0.3.27).
//    Atmosphere 1.12.1 (v0.3.28-v0.3.34): pre-bsd_mitm (v0.3.28-v0.3.29, ams_mitm sha256
//    258f9025...): store trust (c1fe8113...) and ams_mitm-only (9e39d8a9...); with bsd_mitm
//    (v0.3.30-v0.3.34, ams_mitm sha256 2787e80b..., built from official 1.12.1 package3
//    94c2e6f7e438571c51964b2d730c6cc7ab5557e19b2fd0315878c004dd8d56a6): store trust
//    (e008784e...) and ams_mitm-only (f958555e...).
//
// 1.12.2 shipped with both 32 and 120 redirect rules. Keep both variants for upgrades.
int openpak_package_outdated(void) {
    static const struct { const char *sha256; int age; } known[] = {
        {"95c9fdb3c6c00662a0d69336e857bbf916f57021784f7113d9597d68235ba319", 1}, // 1.12.3 HOME title preview
        {"8443f37a2adca9138e146823a6bbb43284ebd6a360d954e046ebd4cc8210a0bd", 1}, // 1.12.3 HOME title preview, module only
        {"65e100d680d2d555a5495401542c8a98b03f9be08961d1efd41db0c38e23aa70", 1}, // 1.12.3 HOME twin-dot build
        {"604fa339d967056bdfb9340780e7820ce37ca93931074cf0512fdf4a6e4d447c", 1}, // 1.12.3 HOME twin-dot build, module only
        {"26a9217d99ce9595dcc3675d870200e14d7800e5393d7831b1b8b261069ea0c5", 1}, // 1.12.3 HOME letter badges
        {"836b8ea54506845326352cb9dd64078bc0641857bc45c697226887777a910fdc", 1}, // 1.12.3 HOME letter badges, module only
        {"76c65f1333ac5b7807c1b6e32ebd58ca4db79b0b1a9cca8381ff8372f6b766b3", 1}, // 1.12.3 HOME friend silhouette
        {"d7bcd2dd9f6d34aff7703bfcac12d1fe1fd3fb78346c24bc9cb3c8f6d7ebec55", 1}, // 1.12.3 HOME friend silhouette, module only
        {"f9e5455323614579f753512044661443ba1de6645f6f667676f80b7febf3edda", 1}, // 1.12.3 store (v0.6.2, pre-event-wake)
        {"230cc85078b681b094616983646f9d8a2041b0c7f25680baa01049c0adb8266f", 1}, // 1.12.3 ams_mitm only (v0.6.2, pre-event-wake)
        {"66a6a4cd0dbaf3bd387f2c35fa925eff224c3f44670a8f9b2068b76249f02bb1", 1}, // 1.12.3 store (v0.6.1, pre-wildcard-fix)
        {"27abf503d7f5ffa44e586349b1c1c3672e92b2414e680279fdde4124a7085702", 1}, // 1.12.3 ams_mitm only (v0.6.1, pre-wildcard-fix)
        {"e2d303d3e03b475c2dc138ea9790b7b9e01526f857518971287ce5d42d325161", 1}, // 1.12.3 store (v0.6.0, pre-nro-wake)
        {"7b1be0c91f30f9865e86b4493843d81c3d78bc35b46d1f7b5451db198ba8c500", 1}, // 1.12.3 ams_mitm only (v0.6.0, pre-nro-wake)
        {"be2e9e11cf0ef736e5acbf9e09bf60997421710dceff085022d9968d2a2f42de", 1}, // 1.12.2 store, 120 redirects
        {"600419f1eb8dbe585a585fa7e659cf6f79dcd9907c7475f5269f9993155bd12e", 1}, // 1.12.2 ams_mitm only, 120 redirects
        {"206daf3ce38328c616163f9ffe7f3c351bcba65232432a1b84eb5265a1bcde9e", 1}, // 1.12.2 store, 32 redirects
        {"0bb6cd3c227d954943175fc3c00187a1adb3bdda284941d6ef395a3409b27050", 1}, // 1.12.2 ams_mitm only, 32 redirects
        {"5567550fc47a48547f169615fbebc9a6cb702af45bab549b31e1bf678447c467", 2}, // 1.11.2 ams_mitm (v0.3.1-v0.3.14)
        {"4e2ac49bb8547c8d17af1ebcc092d60a3c4932a7c31ee2e2bd06113e619530e2", 2}, // 1.11.2 store (v0.3.15-v0.3.17)
        {"12f5eb5225d42ba1f08b285c4b07956c66d32e57b871874b6e5b222c2934b41a", 1}, // 1.12.0 ams_mitm (v0.3.18-v0.3.19)
        {"eff03265fe175feb424c0d7e42726b13f5ef8eb93824e91ce1556f69175815ca", 1}, // 1.12.0 store (v0.3.18-v0.3.19)
        {"175f94de55aa4cf1f704cd110c4339617df0a339537033502b9bce9cde2e031f", 1}, // 1.12.0 dnsfix (v0.3.20-v0.3.27)
        {"9e39d8a9704a1c5e1e67ec16514bf6ce1f0929e020c1cca59bc11b398fb124ad", 1}, // 1.12.1 ams_mitm pre-bsd_mitm (v0.3.28-v0.3.29)
        {"c1fe81136e3def1f989a688296362260dd05f1408bc4a35b6cb4e75f17d46265", 1}, // 1.12.1 store pre-bsd_mitm (v0.3.28-v0.3.29)
        {"f958555e23551afdfec0412fa364d990282e6c0a9fe421ebfa2a4cebaccb4e8f", 1}, // 1.12.1 ams_mitm (v0.3.30-v0.3.34)
        {"e008784e6960390fdee3ad27e34cc1ce91305fa161c0bf3cce5250f3d9673ae8", 1}, // 1.12.1 store (v0.3.30-v0.3.34)
    };
    size_t n=0;uint8_t *b=read_file(OPENPAK_PACKAGE,&n,false);if(!b)return 0;
    int age=0;
    for(size_t i=0;i<sizeof(known)/sizeof(known[0]);++i)
        if(fingerprint(b,n,known[i].sha256)) { age=known[i].age;break; }
    free(b);return age;
}

openpak_stock_state openpak_stock_package_check(char *version, int version_len) {
    if (version && version_len > 0) version[0] = '\0';
    size_t n = 0;
    uint8_t *p = read_file(PACKAGE, &n, false);
    if (!p) return OPENPAK_STOCK_MISSING;
    if (n != PACKAGE_SIZE) {
        free(p);
        return OPENPAK_STOCK_WRONG_SIZE;
    }
    char hex[65];
    hash_hex(p, n, hex);
    free(p);
    if (strcmp(hex, STOCK_SHA256) == 0) {
        if (version && version_len > 0) snprintf(version, (size_t)version_len, "1.12.3");
        return OPENPAK_STOCK_OK;
    }
    const char *old_ver = known_older_stock_version(hex);
    if (old_ver) {
        if (version && version_len > 0) snprintf(version, (size_t)version_len, "%s", old_ver);
        return OPENPAK_STOCK_OUTDATED;
    }
    return OPENPAK_STOCK_CUSTOM;
}

void openpak_custom_home_detect(openpak_home_info *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->qlaunch_exefs = exists(QLAUNCH_DIR "/exefs.nsp") || exists(QLAUNCH_DIR "/exefs/main");
    out->qlaunch_romfs = exists(QLAUNCH_ROMFS_BIN) || dir_nonempty(QLAUNCH_ROMFS_DIR);
    out->overlay_romfs = exists("/atmosphere/contents/010000000000100c/romfs.bin") ||
                         dir_nonempty("/atmosphere/contents/010000000000100c/romfs");

    if (out->qlaunch_exefs) {
        out->kind = OPENPAK_HOME_REPLACEMENT;
        if (exists("/switch/SwitchU") || exists("/switch/NXToggle") || exists("/config/HomeNX")) {
            snprintf(out->name, sizeof(out->name), "CardsNX");
        } else if (exists("/ulaunch")) {
            snprintf(out->name, sizeof(out->name), "uLaunch");
        } else {
            snprintf(out->name, sizeof(out->name), "Custom HOME menu");
        }
    } else if (out->qlaunch_romfs || out->overlay_romfs) {
        out->kind = OPENPAK_HOME_THEME;
        if (exists("/switch/2on1-installer.nro") || exists("/switch/2on1-installer") || exists("/config/2on1")) {
            snprintf(out->name, sizeof(out->name), "2on1 UI");
        } else if (out->qlaunch_romfs) {
            snprintf(out->name, sizeof(out->name), "Custom HOME theme");
        } else {
            snprintf(out->name, sizeof(out->name), "Custom notification overlay");
        }
    } else {
        out->kind = OPENPAK_HOME_STOCK;
        snprintf(out->name, sizeof(out->name), "Stock HOME");
    }
}

// Append-only Hekate configuration helpers.
// OpenPak never modifies any user launch entry in /bootloader/hekate_ipl.ini: it either leaves
// hekate_ipl.ini completely untouched (OPENPAK_BOOT_MORE_CONFIGS) or manages only its own
// "# OpenPak start" ... "# OpenPak end" block (plus [config] autoboot when requested), while
// always keeping /bootloader/ini/openpak.ini up to date.
static bool hekate_text_ok(const uint8_t *s, size_t n) {
    return n <= 65536 && (!n || !memchr(s, 0, n));
}

static const char *hekate_eol(const uint8_t *s, size_t n) {
    const uint8_t *nl = n ? memchr(s, '\n', n) : NULL;
    return nl && nl > s && nl[-1] == '\r' ? "\r\n" : "\n";
}

static bool hekate_line_eq(const uint8_t *s, size_t at, size_t end, const char *lit) {
    while (end > at && s[end - 1] == '\r') --end;
    size_t len = strlen(lit);
    return end - at == len && !memcmp(s + at, lit, len);
}

static bool hekate_is_config(const uint8_t *s, size_t at, size_t end) {
    while (end > at && s[end - 1] == '\r') --end;
    return end - at == 8 && !strncasecmp((const char *)s + at, "[config]", 8);
}

static bool hekate_kv(const uint8_t *s, size_t at, size_t end, const char *key,
                      size_t *val, size_t *val_end) {
    while (end > at && s[end - 1] == '\r') --end;
    size_t kl = strlen(key);
    while (at < end && (s[at] == ' ' || s[at] == '\t')) ++at;
    if (end - at <= kl || strncasecmp((const char *)s + at, key, kl) != 0) return false;
    at += kl;
    while (at < end && (s[at] == ' ' || s[at] == '\t')) ++at;
    if (at == end || s[at++] != '=') return false;
    while (at < end && (s[at] == ' ' || s[at] == '\t')) ++at;
    while (end > at && (s[end - 1] == ' ' || s[end - 1] == '\t')) --end;
    *val = at;
    *val_end = end;
    return true;
}

static int hekate_parse_int(const uint8_t *s, size_t at, size_t end) {
    char tmp[24];
    size_t len = end - at;
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
    memcpy(tmp, s + at, len);
    tmp[len] = '\0';
    return (int)strtol(tmp, NULL, 10);
}

static bool hekate_read_autoboot(const uint8_t *s, size_t n, int *ab, int *abl,
                                 bool *has_ab, bool *has_abl) {
    *ab = 0; *abl = 0;
    if (has_ab) *has_ab = false;
    if (has_abl) *has_abl = false;
    bool in_cfg = false, seen_cfg = false;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t next = e < n ? e + 1 : e;
        if (e > i && s[i] == '[') {
            in_cfg = hekate_is_config(s, i, e);
            if (in_cfg) seen_cfg = true;
        } else if (in_cfg) {
            size_t v, ve;
            if (hekate_kv(s, i, e, "autoboot", &v, &ve)) {
                *ab = hekate_parse_int(s, v, ve);
                if (has_ab) *has_ab = true;
            } else if (hekate_kv(s, i, e, "autoboot_list", &v, &ve)) {
                *abl = hekate_parse_int(s, v, ve);
                if (has_abl) *has_abl = true;
            }
        }
        i = next;
    }
    return seen_cfg;
}

int openpak_hekate_autoboot_status(void) {
    size_t n = 0;
    uint8_t *b = read_file(BOOT, &n, false);
    if (!b) return -1;
    if (!hekate_text_ok(b, n)) { free(b); return -1; }
    int ab = 0, abl = 0;
    hekate_read_autoboot(b, n, &ab, &abl, NULL, NULL);
    free(b);
    return ab > 0 ? 1 : 0;
}

static int hekate_count_entries(const uint8_t *s, size_t n) {
    int count = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t te = e;
        while (te > i && s[te - 1] == '\r') --te;
        if (te - i >= 2 && s[i] == '[' && s[te - 1] == ']' && !hekate_is_config(s, i, e)) {
            ++count;
        }
        i = e < n ? e + 1 : e;
    }
    return count;
}

static bool hekate_has_manual_hoc_kip(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t v, ve;
        if (hekate_kv(s, i, e, "kip1", &v, &ve)) {
            if (v < ve && s[v] == '/') ++v;
            const char *p = "atmosphere/kips/hoc.kip";
            if (ve - v >= strlen(p) && !strncasecmp((const char *)s + v, p, strlen(p))) return true;
        }
        i = e < n ? e + 1 : e;
    }
    return false;
}

// Strip any "# OpenPak start" ... "# OpenPak end" block (plus one blank line before it if at EOF).
static uint8_t *hekate_strip_openpak_block(const uint8_t *s, size_t n, size_t *out_n, bool *removed) {
    if (removed) *removed = false;
    uint8_t *out = malloc(n + 1);
    if (!out) return NULL;
    size_t used = 0;
    bool in_block = false;
    size_t prev_line_start = 0, prev_line_len = 0;
    bool prev_was_blank = false;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t next = e < n ? e + 1 : e;
        if (!in_block && hekate_line_eq(s, i, e, OPENPAK_BOOT_BEGIN)) {
            in_block = true;
            if (removed) *removed = true;
            if (prev_was_blank && prev_line_start + prev_line_len == used) {
                used = prev_line_start;
            }
            prev_was_blank = false;
            i = next;
            continue;
        }
        if (in_block) {
            if (hekate_line_eq(s, i, e, OPENPAK_BOOT_END)) in_block = false;
            i = next;
            continue;
        }
        size_t te = e;
        while (te > i && s[te - 1] == '\r') --te;
        prev_was_blank = (te == i);
        prev_line_start = used;
        prev_line_len = next - i;
        memcpy(out + used, s + i, next - i);
        used += next - i;
        i = next;
    }
    out[used] = '\0';
    *out_n = used;
    return out;
}

// Surgically undo legacy <= v0.6.3 in-place edits (package3-openpak -> package3, hoc/boot/*,
// openpak_ksp) while preserving every other line the user added or changed.
static uint8_t *hekate_strip_legacy_edits(const uint8_t *s, size_t n, size_t *out_n, bool *changed) {
    static const char suffix[] = "-openpak";
    static const char hoc_val[] = "switch/openpak/system/hoc/boot/*";
    if (changed) *changed = false;
    uint8_t *out = malloc(n + 16);
    if (!out) return NULL;
    size_t used = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t next = e < n ? e + 1 : e;
        size_t v, ve;
        if (hekate_kv(s, i, e, "kip1", &v, &ve) &&
            ve - v == strlen(hoc_val) && !strncasecmp((const char *)s + v, hoc_val, ve - v)) {
            if (changed) *changed = true;
            i = next;
            continue;
        }
        if ((hekate_kv(s, i, e, "pkg3", &v, &ve) || hekate_kv(s, i, e, "fss0", &v, &ve)) &&
            boot_package_path(s + v, ve - v, true)) {
            size_t cut = ve - strlen(suffix);
            memcpy(out + used, s + i, cut - i); used += cut - i;
            memcpy(out + used, s + ve, next - ve); used += next - ve;
            if (changed) *changed = true;
            i = next;
            continue;
        }
        if (hekate_kv(s, i, e, "kip1patch", &v, &ve)) {
            bool has_ksp = false;
            char kept[512];
            size_t kl = 0;
            for (size_t a = v; a <= ve;) {
                size_t b = a;
                while (b < ve && s[b] != ',') ++b;
                size_t ts = a, te = b;
                while (ts < te && (s[ts] == ' ' || s[ts] == '\t')) ++ts;
                while (te > ts && (s[te - 1] == ' ' || s[te - 1] == '\t')) --te;
                if (te - ts == strlen(OPENPAK_KSP_PATCH) &&
                    !strncasecmp((const char *)s + ts, OPENPAK_KSP_PATCH, te - ts)) {
                    has_ksp = true;
                } else if (te > ts && kl + (te - ts) + 2 < sizeof(kept)) {
                    if (kl) kept[kl++] = ',';
                    memcpy(kept + kl, s + ts, te - ts);
                    kl += te - ts;
                }
                a = b + 1;
            }
            if (has_ksp) {
                if (changed) *changed = true;
                if (kl > 0) {
                    const char *eol = (e > i && s[e - 1] == '\r') ? "\r\n" : (e < n ? "\n" : "");
                    memcpy(out + used, "kip1patch=", 10); used += 10;
                    memcpy(out + used, kept, kl); used += kl;
                    memcpy(out + used, eol, strlen(eol)); used += strlen(eol);
                }
                i = next;
                continue;
            }
        }
        memcpy(out + used, s + i, next - i);
        used += next - i;
        i = next;
    }
    out[used] = '\0';
    *out_n = used;
    return out;
}

static uint8_t *hekate_set_autoboot(const uint8_t *s, size_t n, int want_ab, int want_abl,
                                    bool force_list_key, size_t *out_n) {
    const char *eol = hekate_eol(s, n);
    size_t el = strlen(eol);
    int cur_ab = 0, cur_abl = 0;
    bool has_ab = false, has_abl = false;
    bool has_cfg = hekate_read_autoboot(s, n, &cur_ab, &cur_abl, &has_ab, &has_abl);
    bool write_list = force_list_key || has_abl || want_abl != 0;

    uint8_t *out = malloc(n + 256);
    if (!out) return NULL;
    size_t used = 0;

    if (!has_cfg) {
        int hdr = snprintf((char *)out, 256,
                           "[config]%sautoboot=%d%sautoboot_list=%d%sbootwait=3%sbacklight=100%s"
                           "autohosoff=0%sautonogc=1%supdater2p=0%s%s",
                           eol, want_ab, eol, want_abl, eol, eol, eol, eol, eol, eol, n ? eol : "");
        if (hdr < 0) { free(out); return NULL; }
        used = (size_t)hdr;
        if (n) { memcpy(out + used, s, n); used += n; }
        out[used] = '\0';
        *out_n = used;
        return out;
    }

    bool in_cfg = false, done_ab = false, done_abl = false;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t next = e < n ? e + 1 : e;
        if (e > i && s[i] == '[') {
            in_cfg = hekate_is_config(s, i, e);
            memcpy(out + used, s + i, next - i); used += next - i;
            if (in_cfg) {
                if (next == e) { memcpy(out + used, eol, el); used += el; }
                if (!has_ab) {
                    used += (size_t)snprintf((char *)out + used, 64, "autoboot=%d%s", want_ab, eol);
                    done_ab = true;
                }
                if (write_list && !has_abl) {
                    used += (size_t)snprintf((char *)out + used, 64, "autoboot_list=%d%s", want_abl, eol);
                    done_abl = true;
                }
            }
            i = next;
            continue;
        }
        size_t v, ve;
        if (in_cfg && !done_ab && hekate_kv(s, i, e, "autoboot", &v, &ve)) {
            used += (size_t)snprintf((char *)out + used, 64, "autoboot=%d%s", want_ab,
                                     (next > e) ? eol : "");
            done_ab = true;
            i = next;
            continue;
        }
        if (in_cfg && write_list && !done_abl && hekate_kv(s, i, e, "autoboot_list", &v, &ve)) {
            used += (size_t)snprintf((char *)out + used, 64, "autoboot_list=%d%s", want_abl,
                                     (next > e) ? eol : "");
            done_abl = true;
            i = next;
            continue;
        }
        memcpy(out + used, s + i, next - i);
        used += next - i;
        i = next;
    }
    out[used] = '\0';
    *out_n = used;
    return out;
}

static size_t hekate_format_entry(char *dst, size_t cap, bool is_emu, bool add_ksp,
                                  bool add_hoc, bool has_icon, const char *eol) {
    return (size_t)snprintf(dst, cap,
        "[%s]%spkg3=atmosphere/package3-openpak%s%s%s%s%s%s%s%s%s",
        is_emu ? "OpenPak (emuMMC)" : "OpenPak (sysMMC)", eol,
        eol,
        is_emu ? "emummcforce=1" : "emummc_force_disable=1", eol,
        add_ksp ? "kip1patch=" OPENPAK_KSP_PATCH : "", add_ksp ? eol : "",
        add_hoc ? "kip1=switch/openpak/system/hoc/boot/*" : "", add_hoc ? eol : "",
        has_icon ? "icon=bootloader/res/icon_switch.bmp" : "", has_icon ? eol : "");
}

// Always write /bootloader/ini/openpak.ini (Hekate More configs).
// On enable, attaches kip1patch=openpak_ksp and HOC kip1= for the active MMC; on Nintendo restore
// (want_ksp=false, want_hoc=false), strips both while keeping plain bootstrap entries.
static bool openpak_ini_write(int running_emu, bool want_ksp, bool want_hoc) {
    char buf[1024];
    bool has_icon = exists("/bootloader/res/icon_switch.bmp");
    bool emu_first = (running_emu != 0);
    size_t pos = (size_t)snprintf(buf, sizeof(buf),
        "; Managed by OpenPak Switch Patcher — Hekate More configs entries.\n");
    for (int pass = 0; pass < 2; ++pass) {
        bool is_emu = (pass == 0) ? emu_first : !emu_first;
        bool match_active = (running_emu >= 0) && ((running_emu == 1) == is_emu);
        pos += hekate_format_entry(buf + pos, sizeof(buf) - pos, is_emu,
                                   want_ksp && match_active, want_hoc && match_active,
                                   has_icon, "\n");
        if (pass == 0 && pos + 2 < sizeof(buf)) buf[pos++] = '\n';
    }
    return replace_file(OPENPAK_INI, buf, pos);
}

static bool hekate_apply_launch(int running_emu, bool want_ksp, bool want_hoc,
                                bool set_autoboot, char *err, int errlen) {
    bool had_boot = exists(BOOT);
    size_t n = 0;
    uint8_t *live = had_boot ? read_file(BOOT, &n, false) : NULL;
    if (had_boot && (!live || !hekate_text_ok(live, n))) {
        free(live);
        snprintf(g_boot_note, sizeof(g_boot_note),
                 "hekate_ipl.ini was left untouched (unreadable or over 64 KiB). Start OpenPak from Hekate -> More configs -> OpenPak.");
        return true;
    }

    const char *eol = live ? hekate_eol(live, n) : "\n";
    size_t el = strlen(eol);
    uint8_t *work = NULL;
    size_t wn = 0;

    if (!live) {
        static const char default_cfg[] =
            "[config]\nautoboot=0\nautoboot_list=0\nbootwait=3\nbacklight=100\n"
            "autohosoff=0\nautonogc=1\nupdater2p=0\n";
        wn = sizeof(default_cfg) - 1;
        work = malloc(wn + 1);
        if (!work) { snprintf(err, errlen, "Out of memory"); return false; }
        memcpy(work, default_cfg, wn + 1);
    } else {
        work = hekate_strip_openpak_block(live, n, &wn, NULL);
        free(live);
        if (!work) { snprintf(err, errlen, "Out of memory"); return false; }
        if (exists(STATE "/boot.original") || exists(STATE "/boot.managed")) {
            bool legacy_changed = false;
            size_t ln = 0;
            uint8_t *cleaned = hekate_strip_legacy_edits(work, wn, &ln, &legacy_changed);
            if (!cleaned) { free(work); snprintf(err, errlen, "Out of memory"); return false; }
            free(work);
            work = cleaned;
            wn = ln;
            erase(STATE "/boot.original");
            erase(STATE "/boot.managed");
            erase(STATE "/boot.absent");
        }
    }

    // Decide which entries go into our appended block.
    bool add_emu = false, add_sys = false;
    if (g_boot_mmc == 1) add_emu = true;
    else if (g_boot_mmc == 2) add_sys = true;
    else if (g_boot_mmc == 0) { add_emu = true; add_sys = true; }
    else {
        if (running_emu == 0) add_sys = true;
        else if (running_emu == 1) add_emu = true;
        else if (openpak_emummc_configured()) add_emu = true;
        else add_sys = true;
    }

    int existing_entries = hekate_count_entries(work, wn);
    int openpak_index = existing_entries + 1;

    // Handle [config] autoboot / autoboot_list.
    if (set_autoboot) {
        if (!exists(AUTOBOOT_ORIG)) {
            int orig_ab = 0, orig_abl = 0;
            hekate_read_autoboot(work, wn, &orig_ab, &orig_abl, NULL, NULL);
            char saved[48];
            int sl = snprintf(saved, sizeof(saved), "%d %d\n", orig_ab, orig_abl);
            if (sl > 0) write_file(AUTOBOOT_ORIG, saved, (size_t)sl);
        }
        size_t an = 0;
        uint8_t *with_ab = hekate_set_autoboot(work, wn, openpak_index, 0, false, &an);
        if (!with_ab) { free(work); snprintf(err, errlen, "Out of memory"); return false; }
        free(work);
        work = with_ab;
        wn = an;
    } else if (exists(AUTOBOOT_ORIG)) {
        size_t sn = 0;
        uint8_t *sb = read_file(AUTOBOOT_ORIG, &sn, false);
        int orig_ab = 0, orig_abl = 0;
        if (sb && sn < 48) {
            char tmp[48];
            memcpy(tmp, sb, sn); tmp[sn] = '\0';
            sscanf(tmp, "%d %d", &orig_ab, &orig_abl);
        }
        free(sb);
        size_t an = 0;
        uint8_t *restored_ab = hekate_set_autoboot(work, wn, orig_ab, orig_abl, orig_abl != 0, &an);
        if (restored_ab) { free(work); work = restored_ab; wn = an; }
        erase(AUTOBOOT_ORIG);
    }

    // Build appended OpenPak block (active MMC first when Both is selected).
    char block[1024];
    size_t bp = 0;
    bp += (size_t)snprintf(block + bp, sizeof(block) - bp, "%s%s", OPENPAK_BOOT_BEGIN, eol);
    bool has_icon = exists("/bootloader/res/icon_switch.bmp");
    bool emu_first = (running_emu != 0);
    bool order[2] = { emu_first, !emu_first };
    int written_entries = 0;
    for (int i = 0; i < 2; ++i) {
        bool is_emu = order[i];
        if ((is_emu && !add_emu) || (!is_emu && !add_sys)) continue;
        if (written_entries > 0) bp += (size_t)snprintf(block + bp, sizeof(block) - bp, "%s", eol);
        bool match_active = (running_emu >= 0) && ((running_emu == 1) == is_emu);
        bp += hekate_format_entry(block + bp, sizeof(block) - bp, is_emu,
                                  want_ksp && match_active, want_hoc && match_active,
                                  has_icon, eol);
        ++written_entries;
    }
    bp += (size_t)snprintf(block + bp, sizeof(block) - bp, "%s%s", OPENPAK_BOOT_END, eol);

    bool need_nl = wn > 0 && work[wn - 1] != '\n';
    bool need_sep = wn > 0;
    size_t total = wn + (need_nl ? el : 0) + (need_sep ? el : 0) + bp;
    if (total > 65536) {
        free(work);
        snprintf(g_boot_note, sizeof(g_boot_note),
                 "hekate_ipl.ini is too large to append (64 KiB limit); left untouched. Start OpenPak from Hekate -> More configs -> OpenPak.");
        return true;
    }

    uint8_t *final = malloc(total);
    if (!final) { free(work); snprintf(err, errlen, "Out of memory"); return false; }
    size_t pos = 0;
    if (wn) { memcpy(final + pos, work, wn); pos += wn; }
    if (need_nl) { memcpy(final + pos, eol, el); pos += el; }
    if (need_sep) { memcpy(final + pos, eol, el); pos += el; }
    memcpy(final + pos, block, bp); pos += bp;
    free(work);

    bool ok = replace_file(BOOT, final, pos);
    free(final);
    if (!ok) {
        snprintf(err, errlen, "Could not update /bootloader/hekate_ipl.ini.");
        return false;
    }
    if (set_autoboot) {
        snprintf(g_boot_note, sizeof(g_boot_note),
                 "OpenPak was added to Hekate and set to start automatically. Hold Volume Down at startup to open Hekate's menu.");
    } else {
        snprintf(g_boot_note, sizeof(g_boot_note),
                 "OpenPak was added to Hekate's Launch menu without changing your other buttons.");
    }
    return true;
}

bool openpak_system_install(char *err,int errlen) {
    ksp_note[0]='\0';
    g_boot_note[0]='\0';
    if((g_boot_mode != OPENPAK_BOOT_MORE_CONFIGS && !recover_file(BOOT)) ||
       !recover_file(OPENPAK_INI) || !recover_file(STORE) || !recover_file(OPENPAK_PACKAGE)) {
        snprintf(err,errlen,"Could not recover interrupted system setup");return false;
    }
    bool ok=false;
    uint8_t *base=NULL,*kip=NULL,*loader=NULL,*fusee=NULL,*previous=NULL,*source=NULL,*ca=NULL,*store=NULL;
    size_t n=0,kn=0,ln=0,fn=0,sn=0,cn=0,outn=0;
    char boot_err[256]="";
    const char *failure="Could not prepare system support";
    base=read_file(PACKAGE,&n,false);
    kip=read_file(ASSET "system/ams_mitm-1.12.3.kip",&kn,true);
    loader=read_file(ASSET "system/loader-1.12.3.kip",&ln,true);
    fusee=read_file(ASSET "system/fusee-1.12.3.bin",&fn,true);
    failure="Cannot read /atmosphere/package3. Check the SD card and reinstall Atmosphere 1.12.3 (5a18bc2f0).";
    if(!base)goto done;
    failure="Wrong /atmosphere/package3 size. Restore Atmosphere 1.12.3 (5a18bc2f0).";
    if(n!=PACKAGE_SIZE)goto done;
    failure="Missing patcher files. Reinstall Switch Patcher.";
    if(!kip || !loader || !fusee)goto done;
    if(!openpak_package_build(base,n,kip,kn,loader,ln,fusee,fn)) {
        // package_build only writes to the buffer on success.
        if(fingerprint(base,n,"946bb5a85c35b1204dfeae230ad3415803e0848745bb41f8e0ccee4ff27a96f9"))
            failure="Found Atmosphere 1.12.2 on SD. Update /atmosphere/package3 to 1.12.3 (5a18bc2f0).";
        else if(fingerprint(base,n,STOCK_SHA256))
            failure="Verified package3 but rebuild failed. Restart in full memory mode or reinstall Switch Patcher.";
        else failure="Unknown /atmosphere/package3 on SD. Restore official Atmosphere 1.12.3 (5a18bc2f0).";
        goto done;
    }
    bool want_hoc = exists(HOC_ADD) || (exists(HOC_ON) && !exists(HOC_DROP));
    int running_emu = on_emummc();
    if (want_hoc) {
        if (running_emu < 0) {
            failure="Could not tell emuMMC from sysMMC. Check Atmosphere and retry.";
            goto done;
        }
        if (g_boot_mode != OPENPAK_BOOT_MORE_CONFIGS && exists(BOOT)) {
            size_t bn = 0;
            uint8_t *b = read_file(BOOT, &bn, false);
            bool bad_hoc = b && hekate_text_ok(b, bn) && hekate_has_manual_hoc_kip(b, bn);
            free(b);
            if (bad_hoc) {
                failure="Check CFW boot entry. Remove manual kip1=atmosphere/kips/hoc.kip first.";
                goto done;
            }
        }
    }
    failure="Another tool's certificate overlay is in place; it was left alone";
    if(!managed_or_original(STORE,STATE "/certificate.managed",STATE "/certificate.original",STATE "/certificate.absent")
       && !openpak_store_file_is_ours())goto done;
    // First installs and current packages need no second 8 MiB buffer. For an
    // unknown package, compare against the pre-store ams_mitm-only build too.
    if(exists(OPENPAK_PACKAGE) && !same_file(OPENPAK_PACKAGE,base,n) &&
       !openpak_package_outdated() && !package_is_ours(OPENPAK_PACKAGE,kip,kn,loader,ln,fusee,fn,base,n)) {
        size_t pn=0;
        previous=read_file(PACKAGE,&pn,false);
        failure="Could not verify the legacy package3. Check the SD card and restart in full memory mode.";
        if(!previous || !openpak_package_build(previous,pn,kip,kn,NULL,0,NULL,0))goto done;
        failure="OpenPak boot package changed; existing file preserved";
        if(!same_file(OPENPAK_PACKAGE,previous,pn))goto done;
        free(previous);previous=NULL;
    }
    failure="Could not read the system certificates";
    source=system_store(&sn);ca=read_file(ASSET "ca.der",&cn,true);
    if(!source||!ca)goto done;
    if(openpak_store_is_ours(source,sn,ca,cn)) { store=source;outn=sn;source=NULL; }
    else if(!openpak_store_replace(source,sn,ca,cn,&store,&outn))goto done;
    failure="Could not prepare fallback client certificate";
    if(!client_cert_install())goto done;
    failure="Could not install HOME menu branding";
    if(!qlaunch_brand_install())goto done;
    failure="Could not back up system setup";
    // Our own overlay is never recorded as the file that was here first. Without this, a console
    // whose /switch/openpak/system folder was deleted while OpenPak was on would back the overlay
    // up as the original, and selecting Nintendo would restore it — leaving the OpenPak CA
    // trusted by a console that asked to go back.
    if(!exists(STATE "/certificate.original") && !exists(STATE "/certificate.absent") &&
       exists(STORE) && openpak_store_file_is_ours() &&
       !write_file(STATE "/certificate.absent","",0))goto done;
    if(!backup(STORE,STATE "/certificate.original",STATE "/certificate.absent"))goto done;
    // Never fails the switch: without it only Save Data Cloud is missing, and ksp_note says why.
    // patches.ini is always written BEFORE any boot entry asks for kip1patch=openpak_ksp.
    bool ksp_active = ksp_install(running_emu == 0 ? "[OpenPak (sysMMC)]" : "[OpenPak (emuMMC)]");
    failure="Could not save OpenPak boot package";
    if(!replace_file(OPENPAK_PACKAGE,base,n))goto done;
    failure="Could not record system setup";
    if(!write_file(STATE "/certificate.managed",store,outn))goto done;
    failure="Could not save the certificate overlay";
    if(!replace_file(STORE,store,outn) || !erase(CACHE))goto done;
    failure="Could not write /bootloader/ini/openpak.ini";
    if(!openpak_ini_write(running_emu, ksp_active, want_hoc)) {
        restore(STORE,STATE "/certificate.original",STATE "/certificate.absent");goto done;
    }
    if (g_boot_mode == OPENPAK_BOOT_MORE_CONFIGS) {
        write_file(BOOT_MODE_FILE, "more\n", 5);
        snprintf(g_boot_note, sizeof(g_boot_note),
                 "Your main Hekate menu was left untouched. Start OpenPak from Hekate -> More configs -> OpenPak.");
    } else {
        bool set_ab = (g_boot_mode == OPENPAK_BOOT_AUTOBOOT);
        if (!hekate_apply_launch(running_emu, ksp_active, want_hoc, set_ab, boot_err, sizeof(boot_err))) {
            restore(STORE,STATE "/certificate.original",STATE "/certificate.absent");
            failure = boot_err[0] ? boot_err : "Could not update Hekate configuration";
            goto done;
        }
        write_file(BOOT_MODE_FILE, set_ab ? "autoboot\n" : "launch\n", set_ab ? 9 : 7);
    }
    ok=true;
done:
    free(base);free(kip);free(loader);free(fusee);free(previous);free(source);free(ca);free(store);
    if(ok && !rewards_install()) {
        snprintf(err,errlen,"System updated, but Rewards could not be installed. Check SD space and retry.");
        return false;
    }
    if(!ok)snprintf(err,errlen,"%s",failure);
    return ok;
}

// fusee loads /atmosphere/kips before package3 and keeps the first KIP of each program id, so a
// Loader there (Horizon OC's hoc.kip is one) replaces the one OpenPak puts in its package, and
// store titles stop launching. Same test as fusee: a .kip or .kip1 name, KIP1, and a file size
// that matches the header. The file is only named, never touched.
static bool loader_override(char *name,int len,bool skip_hoc) {
    char dir[512];path(dir,"/atmosphere/kips");
    DIR *d=opendir(dir);if(!d)return false;
    bool found=false;
    for(struct dirent *e;!found && (e=readdir(d));) {
        if(skip_hoc && !strcasecmp(e->d_name,"hoc.kip"))continue;
        size_t nl=strlen(e->d_name);
        if(!(nl>=4 && !strcmp(e->d_name+nl-4,".kip")) && !(nl>=5 && !strcmp(e->d_name+nl-5,".kip1")))continue;
        char full[800];snprintf(full,sizeof(full),"%s/%s",dir,e->d_name);
        FILE *f=fopen(full,"rb");if(!f)continue;
        uint8_t k[0x100];struct stat st;
        found=fread(k,1,sizeof(k),f)==sizeof(k) && !stat(full,&st) && S_ISREG(st.st_mode) && !memcmp(k,"KIP1",4) &&
              !memcmp(k+0x10,LOADER_ID,8) && (uint64_t)st.st_size==kip_size(k);
        fclose(f);
        if(found)snprintf(name,len,"%s",e->d_name);
    }
    closedir(d);return found;
}

bool openpak_loader_override(char *name,int len) {
    return loader_override(name,len,false);
}

// External HOC files are global to the SD. Store backups outside Atmosphere's
// scan paths. The flag is always installed last and removed first.
typedef struct { const char *live, *asset, *sha, *original, *stage; } HocFile;
// Legacy bundled sys-clk-hoc.nsp (v0.3.43-v0.4.1, ppkantorski 2.6.1.3, exposed "sys:clk" only).
// Accepted when upgrading in place to hoc-clk.nsp ("hoc:clk") or disabling HOC.
#define HOC_CLK_LEGACY_SHA "c535dd96c1c6275535da29f80dc81222666d55852bf367fcd9d9bf9e43aa9739"
static const HocFile hoc_files[] = {
    {HOC_BOOT "/hoc.kip", ASSET "hoc/hoc.kip", HOC_SHA,
     HOC_DIR "/boot.kip.original", HOC_DIR "/boot.stage"},
    {"/atmosphere/kips/hoc.kip", ASSET "hoc/hoc.kip", HOC_SHA,
     HOC_DIR "/hoc.kip.original", HOC_DIR "/loader.stage"},
    {HOC_TITLE "/exefs.nsp", ASSET "hoc/hoc-clk.nsp",
     "978204772147af901d516a898e7c321f639bf2190b94a97a62e6f3a3dd69a09b",
     HOC_DIR "/exefs.nsp.original", HOC_DIR "/clock.stage"},
    {HOC_TITLE "/flags/boot2.flag", NULL, NULL,
     HOC_DIR "/boot2.flag.original", HOC_DIR "/flag.stage"}
};
enum { HOC_COUNT = sizeof(hoc_files)/sizeof(hoc_files[0]) };

#include "hoc_migration.inc"

static bool hoc_matches_ex(const HocFile *f,const char *file,bool allow_legacy_clock) {
    if(!f->sha)return same_file(file,"",0);
    size_t n=0;
    uint8_t *b=read_file(file,&n,false);
    bool ok=false;
    if(b) {
        if(f==hoc_files || f==hoc_files+1)ok=hoc_loader_matches(b,n);
        else if(f==hoc_files+2)ok=fingerprint(b,n,f->sha) || (allow_legacy_clock && fingerprint(b,n,HOC_CLK_LEGACY_SHA));
        else ok=fingerprint(b,n,f->sha);
    }
    free(b);
    return ok;
}
static bool hoc_matches(const HocFile *f,const char *file) { return hoc_matches_ex(f,file,false); }

bool openpak_hoc_active(void) {
    if(!exists(HOC_ON) || exists(HOC_DROP))return false;
    for(int i=0;i<HOC_COUNT;i++)
        if(!hoc_matches(&hoc_files[i],hoc_files[i].live))return false;
    return true;
}
bool openpak_hoc_accepted(void) { return same_file(HOC_ACCEPT,"yes",3); }

// The journal records which destinations existed before the first rename.
// Recover in reverse order, even after a power loss between two renames.
static bool hoc_undo(void) {
    bool adding=exists(HOC_ADD);
    const char *journal=adding?HOC_ADD:HOC_DROP;
    if(!exists(journal))return true;
    if(adding && (exists(HOC_DROP) || exists(HOC_ON)))return false;
    size_t n=0;
    uint8_t *b=read_file(journal,&n,false);
    int prior=b && (n==1 || (adding && n==33)) ? b[0] : -1;
    free(b);
    if(prior<0 || prior>=(1<<HOC_COUNT))return false;
    for(int j=0;j<HOC_COUNT;j++) {
        int i=adding?HOC_COUNT-1-j:j;
        const HocFile *f=&hoc_files[i];
        if(adding) {
            bool had=prior&(1<<i);
            if(had && !exists(f->original))continue; // not moved, or already restored
            if(exists(f->live) && (!hoc_matches(f,f->live) || !erase(f->live)))return false;
            if(had && !move(f->original,f->live))return false;
        } else if((prior&(1<<i)) && !exists(f->live)) {
            if(!hoc_matches_ex(f,f->stage,true) || !move(f->stage,f->live))return false;
        }
    }
    return erase(journal);
}

bool openpak_hoc_recover(void) {
    // Removing the active marker commits a deactivation.
    if(exists(HOC_DROP) && !exists(HOC_ON) && !exists(HOC_ADD))return erase(HOC_DROP);
    return hoc_undo();
}

bool openpak_hoc_finish(bool success,char *err,int len) {
    if(success && exists(HOC_ADD)) {
        if(move(HOC_ADD,HOC_ON)) {
            replace_file(HOC_ACCEPT,"yes",3); // if unavailable, ask again next time
            return true;
        }
        success=false;
    } else if(success && exists(HOC_DROP)) {
        if(erase(HOC_ON)) {
            erase(HOC_DROP);
            for(int i=0;i<HOC_COUNT;i++)erase(hoc_files[i].stage);
            return true;
        }
        success=false;
    } else if(success)return true;
    if(!hoc_undo())snprintf(err,len,"HOC recovery failed. Check SD backups before rebooting.");
    else if(!err[0])snprintf(err,len,"Could not commit HOC mode. Retry before rebooting.");
    return false;
}

static bool hoc_boot_clean(bool active) {
    char dir[512];path(dir,HOC_BOOT);
    DIR *d=opendir(dir);
    if(!d)return errno==ENOENT;
    bool clean=true;
    for(struct dirent *e;(e=readdir(d));) {
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        if(active && !strcasecmp(e->d_name,"hoc.kip"))continue;
        clean=false;break;
    }
    closedir(d);
    return clean;
}

bool openpak_hoc_begin(bool enable,char *err,int len) {
    return openpak_hoc_begin_import(enable,NULL,err,len);
}

bool openpak_hoc_begin_import(bool enable,const HocPreview *preview,char *err,int len) {
    if(!openpak_hoc_recover()) {
        snprintf(err,len,"HOC recovery failed. Check SD backups before rebooting.");return false;
    }
    uint8_t settings[HOC_BYTES],record[33]={0};
    HocPreview current;
    if(preview && (!enable || !preview->valid || !hoc_scan(&current,settings) || !current.valid ||
                   strcmp(current.path,preview->path) || memcmp(current.digest,preview->digest,32))) {
        snprintf(err,len,"HOC source changed or unsupported. Review it again.");return false;
    }
    bool active=exists(HOC_ON);
    if(!enable && !active)return true;
    if(enable && on_emummc()<0) {
        snprintf(err,len,"Could not tell emuMMC from sysMMC. Check Atmosphere and retry.");return false;
    }
    if(enable) {
        char other[128];
        if(!hoc_boot_clean(active) || loader_override(other,sizeof(other),true) || exists(HOC_TITLE "/exefs")) {
            snprintf(err,len,"Conflicting Loader or clock override. Back it up and disable it first.");return false;
        }
        size_t n=0;
        uint8_t *base=read_file(PACKAGE,&n,false);
        bool valid=base && n==PACKAGE_SIZE && fingerprint(base,n,STOCK_SHA256);
        free(base);
        if(!valid) {
            snprintf(err,len,"HOC needs official Atmosphere 1.12.3 (5a18bc2f0).");return false;
        }
        if(active && openpak_hoc_active())return true;
        if(active && hoc_matches(&hoc_files[0],hoc_files[0].live) &&
           hoc_matches(&hoc_files[1],hoc_files[1].live) &&
           hoc_matches(&hoc_files[3],hoc_files[3].live) &&
           hoc_matches_ex(&hoc_files[2],hoc_files[2].live,true)) {
            size_t cn=0;
            uint8_t *clk=read_file(hoc_files[2].asset,&cn,true);
            bool ok=clk && fingerprint(clk,cn,hoc_files[2].sha) && replace_file(hoc_files[2].live,clk,cn);
            free(clk);
            if(ok)return true;
            snprintf(err,len,"HOC assets missing or damaged. Reinstall Switch Patcher.");return false;
        }
        if(active) {
            snprintf(err,len,"HOC files changed. Select standard OpenPak before reinstalling HOC.");return false;
        }
    }
    uint8_t prior=0;
    for(int i=0;i<HOC_COUNT;i++) {
        const HocFile *f=&hoc_files[i];
        char full[512];path(full,f->live);
        struct stat st;
        if(stat(full,&st)==0) {
            if(!S_ISREG(st.st_mode) || (enable?exists(f->original):!hoc_matches_ex(f,f->live,true))) {
                snprintf(err,len,"HOC conflict. Check changed files and /switch/openpak/system/hoc.");return false;
            }
            prior|=1<<i;
        } else if(errno!=ENOENT)goto io_error;
        if(enable) {
            size_t n=0;
            uint8_t *data=f->asset?read_file(f->asset,&n,true):NULL;
            if(f->asset && (!data || !fingerprint(data,n,f->sha))) {
                free(data);snprintf(err,len,"HOC assets missing or damaged. Reinstall Switch Patcher.");return false;
            }
            if(preview && i<2) {
                if(n!=layouts[0].size) { free(data);goto io_error; }
                memcpy(data+layouts[0].offset+4*HOC_FIRST,settings,HOC_BYTES);
                hash(record+1,data,n);
            }
            bool staged=write_file(f->stage,data?data:(const uint8_t *)"",n);
            free(data);
            if(!staged)goto io_error;
            for(char *c=full+1;*c;c++)if(*c=='/') { *c=0;mkdir(full,0777);*c='/'; }
        } else if(!erase(f->stage))goto io_error;
    }
    record[0]=prior;
    if(!replace_file(enable?HOC_ADD:HOC_DROP,record,preview?sizeof(record):1))goto io_error;
    for(int i=HOC_COUNT-1;i>=0;i--) {
        const HocFile *f=&hoc_files[i];
        if((prior&(1<<i)) && !move(f->live,enable?f->original:f->stage))goto rollback;
    }
    if(enable)for(int i=0;i<HOC_COUNT;i++) {
        const HocFile *f=&hoc_files[i];
        if(!move(f->stage,f->live) || !hoc_matches(f,f->live))goto rollback;
    }
    return true;
rollback:
    snprintf(err,len,"HOC file change failed. Check SD card.");
    return openpak_hoc_finish(false,err,len);
io_error:
    snprintf(err,len,"Cannot stage HOC files. Check SD space and permissions.");return false;
}

static bool managed_or_original(const char *p,const char *managed,const char *original,const char *absent) {
    if(!exists(managed) && !exists(original) && !exists(absent))return true;
    if(!exists(p))return exists(absent);
    size_t n=0;uint8_t *b=read_file(p,&n,false);if(!b)return false;
    bool ok=same_file(managed,b,n)||same_file(original,b,n);free(b);return ok;
}
static bool system_remove(char *err,int errlen) {
    g_boot_note[0]='\0';
    if(!recover_file(BOOT) || !recover_file(OPENPAK_INI) || !recover_file(STORE)) {
        snprintf(err,errlen,"Could not recover interrupted system setup");return false;
    }
    if(!exists(STATE "/boot.original") && !exists(STATE "/boot.managed") && !exists(STATE "/boot.absent") &&
       !exists(BOOT_MODE_FILE) && !exists(AUTOBOOT_ORIG) &&
       !exists(STATE "/certificate.original") && !exists(STATE "/certificate.absent") &&
       !exists(CLIENT_CERT_LIVE) && !exists(CLIENT_KEY_LIVE) && !exists(QLAUNCH_BRAND_LIVE)) {
        // Still strip KSP/HOC flags from openpak.ini if present.
        if(exists(OPENPAK_INI)) openpak_ini_write(on_emummc(), false, false);
        return true;
    }
    if(!managed_or_original(STORE,STATE "/certificate.managed",STATE "/certificate.original",STATE "/certificate.absent")
       && !openpak_store_file_is_ours()) {
        snprintf(err,errlen,"Certificate overlay changed. Back it up and undo the other tool's changes before retrying Nintendo.");return false;
    }
    // Strip KSP/HOC from /bootloader/ini/openpak.ini while keeping plain bootstrap entries.
    if(exists(OPENPAK_INI) && !openpak_ini_write(on_emummc(), false, false)) {
        snprintf(err,errlen,"Could not clean /bootloader/ini/openpak.ini.");return false;
    }
    // Clean /bootloader/hekate_ipl.ini: remove our appended block, restore saved Auto Boot,
    // and surgically undo legacy <= v0.6.3 edits without ever failing on user additions.
    if(exists(BOOT)) {
        size_t n = 0;
        uint8_t *live = read_file(BOOT, &n, false);
        if(live && hekate_text_ok(live, n)) {
            bool modified = false, block_removed = false, legacy_changed = false;
            size_t wn = 0;
            uint8_t *work = hekate_strip_openpak_block(live, n, &wn, &block_removed);
            if(!work) { free(live); snprintf(err,errlen,"Out of memory");return false; }
            modified |= block_removed;
            if(exists(STATE "/boot.original") || exists(STATE "/boot.managed")) {
                size_t ln = 0;
                uint8_t *cleaned = hekate_strip_legacy_edits(work, wn, &ln, &legacy_changed);
                if(!cleaned) { free(work);free(live);snprintf(err,errlen,"Out of memory");return false; }
                free(work); work = cleaned; wn = ln;
                modified |= legacy_changed;
            }
            if(exists(AUTOBOOT_ORIG)) {
                size_t sn = 0;
                uint8_t *sb = read_file(AUTOBOOT_ORIG, &sn, false);
                int orig_ab = 0, orig_abl = 0;
                if(sb && sn < 48) {
                    char tmp[48];
                    memcpy(tmp, sb, sn); tmp[sn] = '\0';
                    sscanf(tmp, "%d %d", &orig_ab, &orig_abl);
                }
                free(sb);
                size_t an = 0;
                uint8_t *restored_ab = hekate_set_autoboot(work, wn, orig_ab, orig_abl, orig_abl != 0, &an);
                if(restored_ab) { free(work); work = restored_ab; wn = an; modified = true; }
            }
            if(modified && !replace_file(BOOT, work, wn)) {
                free(work); free(live);
                snprintf(err,errlen,"Could not update hekate_ipl.ini. Backups kept.");return false;
            }
            free(work);
        }
        free(live);
    }
    if(!restore(STORE,STATE "/certificate.original",STATE "/certificate.absent") || !erase(CACHE)) {
        snprintf(err,errlen,"Could not restore system setup; originals kept");return false;
    }
    // Keep the now-inactive package: it may still be open by the current boot.
    // It is no longer selected and an identical file can be reused on re-enable.
    const char *files[]={"boot.original","boot.absent","boot.managed","boot.mode","autoboot.original",
                         "certificate.original","certificate.absent","certificate.managed"};
    for(size_t i=0;i<sizeof(files)/sizeof(files[0]);++i) { char p[256];snprintf(p,sizeof(p),STATE "/%s",files[i]);if(!erase(p)) { snprintf(err,errlen,"Restored system; could not remove backup metadata");return false; } }
    if(!client_cert_remove()) { snprintf(err,errlen,"Restored system; could not remove fallback client certificate");return false; }
    if(!qlaunch_brand_remove()) { snprintf(err,errlen,"Restored system; could not remove HOME menu branding");return false; }
    erase(HOME_SETTINGS_LIVE);
    // Only restore exosphere.ini if an earlier v0.3.x build modified it; v0.4.0+ never edits it.
    if(exists(STATE "/exosphere.previous")) {
        if(!openpak_exosphere_blank(true,err,errlen))return false;
        erase(STATE "/exosphere.previous");
    }
    snprintf(g_boot_note, sizeof(g_boot_note),
             "OpenPak was removed. Start your Switch from your regular Hekate menu.");
    return true;
}
bool openpak_system_remove(char *err,int errlen) {
    ksp_note[0]='\0';
    if(!rewards_remove()) {
        snprintf(err,errlen,"Could not remove the Rewards applet. Check the SD card and retry.");
        return false;
    }
    if(!system_remove(err,errlen))return false;
    // After hekate_ipl.ini is back: hekate must never be asked for a set patches.ini no longer has.
    ksp_remove();
    return true;
}

// /atmosphere/config/override_config.ini, [hbl_config]: which programs Atmosphère's Loader swaps
// for the Homebrew Menu (libstratosphere cfg_override.board.nintendo_nx.inc, 1.11.2). Slot 0 is
// the Album (010000000000100D) with override_key_0=!R unless the file says otherwise: hbmenu
// unless R is held. "R" turns that round, hbmenu only while R is held, so the Album opens the
// Album. The Loader rereads the file at every launch, the way inih reads it: ';' and '#' start a
// comment line and a ';' after whitespace an inline one, '=' or ':' separates, sections and
// names in any case, an indented line continues the previous value, the last value wins, and
// program_id and override_key are slot 0's too. No file is all defaults.
#define OVERRIDE "/atmosphere/config/override_config.ini"
#define ALBUM 0x010000000000100DULL
static const char album_file[]="[hbl_config]\nprogram_id_0=010000000000100D\noverride_key_0=R\n";

static bool ini_space(uint8_t c) { return c==' '||c=='\t'||c=='\r'||c=='\v'||c=='\f'; }
static bool ini_name(const uint8_t *s,size_t n,const char *name) { return n==strlen(name) && !strncasecmp((const char *)s,name,n); }
// inih's find_chars_or_comment: the first of chars, or a ';' that follows whitespace.
static size_t ini_find(const uint8_t *s,size_t at,size_t end,const char *chars) {
    bool was_space=false;
    for(;at<end && !(chars && strchr(chars,s[at])) && !(was_space && s[at]==';');++at)was_space=ini_space(s[at]);
    return at;
}

int openpak_album_build(const uint8_t *s,size_t n,uint8_t **out,size_t *out_size) {
    const char *add=album_file;size_t at=0,cut=0;char line[64];   // add goes in at `at`, over cut bytes
    if(!s)n=0;
    else {
        if(n>65536 || memchr(s,0,n))return -1;
        unsigned long long slot[8]={ALBUM};
        bool hbl=false,first=false,seen=false,have_key=false;
        size_t key_at=0,key_end=0,insert=0,prev_at=0,prev_len=0;   // prev: the name a continuation extends
        for(size_t i=0;i<n;) {
            size_t b=i,e=i;while(e<n && s[e]!='\n')++e;size_t next=e<n?e+1:e;i=next;
            if(b==0 && n>=3 && !memcmp(s,"\xEF\xBB\xBF",3))b=3;
            size_t ve=e;while(ve>b && ini_space(s[ve-1]))--ve;
            size_t st=b;while(st<ve && ini_space(s[st]))++st;
            if(st==ve)continue;                                   // blank
            size_t name=prev_at,name_len=prev_len,vs=st;
            if(s[st]==';' || s[st]=='#') name_len=0;
            else if(prev_len && st>b) {}                          // continuation: the whole line is the value
            else if(s[st]=='[') {
                size_t c=ini_find(s,st+1,ve,"]");
                if(c<ve && s[c]==']') {
                    hbl=ini_name(s+st+1,c-st-1,"hbl_config");prev_len=0;
                    first=hbl && !seen;seen|=hbl;
                }
                name_len=0;
            } else {
                size_t sep=ini_find(s,st,ve,"=:");
                if(sep<ve && (s[sep]=='=' || s[sep]==':')) {
                    name=prev_at=st;name_len=sep-st;while(name_len && ini_space(s[st+name_len-1]))--name_len;
                    prev_len=name_len;
                    vs=sep+1;ve=ini_find(s,vs,ve,NULL);
                    while(vs<ve && ini_space(s[vs]))++vs;
                    while(ve>vs && ini_space(s[ve-1]))--ve;
                } else name_len=0;                                // inih skips the line
            }
            // The end of the first [hbl_config], blank lines aside: where a missing key goes.
            if(first)insert=next;
            if(!hbl || !name_len)continue;
            char value[64];snprintf(value,sizeof(value),"%.*s",(int)(ve-vs),(const char *)s+vs);
            const uint8_t *k=s+name;
            if(ini_name(k,name_len,"program_id"))slot[0]=strtoull(value,NULL,16);
            else if(name_len==12 && !strncasecmp((const char *)k,"program_id_",11) && k[11]>='0' && k[11]<='7')
                slot[k[11]-'0']=strtoull(value,NULL,16);
            else if(ini_name(k,name_len,"override_key") || ini_name(k,name_len,"override_key_0")) {
                have_key=true;key_at=vs;key_end=ve;
            }
        }
        // Somebody chose what slot 0 overrides, or sends the Album to hbmenu from another slot.
        if(slot[0]!=ALBUM)return -1;
        for(int i=1;i<8;++i) if(slot[i]==ALBUM)return -1;
        char key[8]="!R";
        if(have_key) {
            if(key_end-key_at>=sizeof(key))return -1;
            memcpy(key,s+key_at,key_end-key_at);key[key_end-key_at]=0;
        }
        if(!strcasecmp(key,"R"))return 0;
        if(strcasecmp(key,"!R"))return -1;                        // a key somebody else chose
        if(have_key) { at=key_at;cut=key_end-key_at;add="R"; }
        else {
            at=seen?insert:n;
            // The next line that is not blank or a comment must not become more of our value.
            for(size_t j=at;j<n;) {
                size_t t=j;while(t<n && ini_space(s[t]))++t;
                if(t<n && s[t]!='\n' && s[t]!=';' && s[t]!='#') { if(t>j)return -1;break; }
                while(t<n && s[t]!='\n')++t;
                j=t+1;
            }
            const uint8_t *nl=memchr(s,'\n',n);
            const char *eol=nl && nl>s && nl[-1]=='\r'?"\r\n":"\n";
            snprintf(line,sizeof(line),"%s%s%soverride_key_0=R%s",at && s[at-1]!='\n'?eol:"",
                     seen?"":"[hbl_config]",seen?"":eol,eol);
            add=line;
        }
    }
    size_t al=strlen(add),size=n-cut+al;
    uint8_t *b=malloc(size);if(!b)return -2;
    if(at)memcpy(b,s,at);
    memcpy(b+at,add,al);
    if(n>at+cut)memcpy(b+at+al,s+at+cut,n-at-cut);
    *out=b;*out_size=size;return 1;
}

#define ALBUM_MANAGED STATE "/album.managed"
#define ALBUM_ORIGINAL STATE "/album.original"
#define ALBUM_ABSENT STATE "/album.absent"
static bool album_tracked(void) { return exists(ALBUM_MANAGED) || exists(ALBUM_ORIGINAL) || exists(ALBUM_ABSENT); }

bool openpak_album_install(char *note,int len) {
    note[0]='\0';
    if(!recover_file(OVERRIDE)) { snprintf(note,len,"Could not recover override_config.ini."); return false; }
    bool ok=false,present=exists(OVERRIDE);
    size_t n=0,sn=0,on=0;uint8_t *file=present?read_file(OVERRIDE,&n,false):NULL,*saved=NULL,*out=NULL;
    const uint8_t *from=file,*want;size_t fn=n,wn;int r;
    const char *failure="Could not read override_config.ini.";
    if(present && !file)goto done;
    failure="Could not record the Album setup.";
    if(!album_tracked()) {
        // A file exactly as OpenPak creates it is OpenPak's, also with the record of it gone: no
        // file was there first, so disable deletes it.
        if(file && n==sizeof(album_file)-1 && !memcmp(file,album_file,n) &&
           (!write_file(ALBUM_ABSENT,"",0) || !write_file(ALBUM_MANAGED,file,n)))goto done;
    } else if(!managed_or_original(OVERRIDE,ALBUM_MANAGED,ALBUM_ORIGINAL,ALBUM_ABSENT)) {
        // Changed since OpenPak edited it: whoever changed it keeps it.
        ok=file && openpak_album_build(file,n,&out,&on)==0;
        failure="Album left as it is: override_config.ini changed after OpenPak edited it.";
        goto done;
    }
    // Built from the file that was here first, as hekate_ipl.ini is.
    failure="Could not read the saved override_config.ini.";
    if(exists(ALBUM_ORIGINAL)) { if(!(saved=read_file(ALBUM_ORIGINAL,&sn,false)))goto done;from=saved;fn=sn; }
    else if(exists(ALBUM_ABSENT)) { from=NULL;fn=0; }
    r=openpak_album_build(from,fn,&out,&on);
    failure=r==-2?"Out of memory.":"Album left as it is: override_config.ini has its own Homebrew Menu setup.";
    if(r<0)goto done;
    if(r==0 && !album_tracked()) { ok=true;goto done; }         // already so, and the user's: nothing to record
    want=r?out:from;wn=r?on:fn;
    failure="Could not back up override_config.ini.";
    if(!backup(OVERRIDE,ALBUM_ORIGINAL,ALBUM_ABSENT))goto done;
    failure="Could not record the Album setup.";
    if(!write_file(ALBUM_MANAGED,want,wn))goto done;
    failure="Could not update override_config.ini.";
    ok=replace_file(OVERRIDE,want,wn);
done:
    if(!ok)snprintf(note,len,"%s",failure);
    free(file);free(saved);free(out);return ok;
}

bool openpak_album_remove(char *note,int len) {
    note[0]='\0';
    if(!recover_file(OVERRIDE)) { snprintf(note,len,"Could not recover override_config.ini."); return false; }
    if(!album_tracked())return true;
    if(!managed_or_original(OVERRIDE,ALBUM_MANAGED,ALBUM_ORIGINAL,ALBUM_ABSENT)) {
        snprintf(note,len,"override_config.ini changed after OpenPak edited it; left as it is.");return false;
    }
    if(!restore(OVERRIDE,ALBUM_ORIGINAL,ALBUM_ABSENT)) { snprintf(note,len,"Could not restore override_config.ini.");return false; }
    if(!erase(ALBUM_MANAGED) || !erase(ALBUM_ORIGINAL) || !erase(ALBUM_ABSENT)) {
        snprintf(note,len,"Restored override_config.ini; could not remove its backup.");return false;
    }
    return true;
}

// openpak-fetchd (console/openpak-fetchd): a boot2 sysmodule that keeps the OpenPak block of the
// hosts files in step with openpak.org (signed ceiling + profile, pinned key, one-way version
// rule) and tells dns_mitm to reload. Selecting OpenPak installs it, Nintendo removes all of it:
// a console that is not on OpenPak never has a boot2 sysmodule of ours. The binary is the NRO's
// romfs:/openpak/system/openpak-fetchd.nsp, refused unless it is the one recorded in fetchd_asset.h.
// fetchd only edits a block that is already there, so this runs after the hosts files are written.
// OQB: 01FE... cae en el rango de los juegos (0100000000010000..01FFFFFFFFFFFFFF) y Loader no abre
// al encender un titulo de ese rango que no tenga un juego instalado detras (2002-6905): el modulo
// quedaba en la SD sin encenderse nunca. Loader pone el numero de la carpeta, asi que basta con otra.
#define FETCHD_DIR "/atmosphere/contents/4200000000000F00"
#define FETCHD_OLD_DIR "/atmosphere/contents/01FE000000000F00"
#define FETCHD_NSP FETCHD_DIR "/exefs.nsp"
#define FETCHD_FLAG FETCHD_DIR "/flags/boot2.flag"
#define FETCHD_GATE "/atmosphere/openpak-fetchd.auto"     // persistent: run every boot, and write
#define FETCHD_STOP "/atmosphere/openpak-fetchd.stop"
#define FETCHD_NOBADGES "/atmosphere/openpak-fetchd.nobadges"
#define FETCHD_LOG "/atmosphere/openpak-fetchd.log"
#define FETCHD_FRESH_SECONDS (12*3600)                    // a cycle every 6 h of uptime

static bool has_suffix(const char *s,const char *suffix) {
    size_t n=strlen(s),k=strlen(suffix);return n>=k && !strcmp(s+n-k,suffix);
}
// Removes a file or a folder tree under the card root. Folders of ours are flat or one level deep.
static bool erase_tree(const char *p,int depth) {
    char full[512];path(full,p);
    struct stat st;if(lstat(full,&st))return errno==ENOENT;
    if(!S_ISDIR(st.st_mode))return remove(full)==0;
    if(depth>4)return false;
    DIR *d=opendir(full);if(!d)return false;
    bool ok=true;
    for(struct dirent *e;(e=readdir(d));) {
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        char child[512];snprintf(child,sizeof(child),"%s/%s",p,e->d_name);
        if(!erase_tree(child,depth+1))ok=false;
    }
    closedir(d);
    return rmdir(full)==0 && ok;
}
// Everything fetchd leaves on the card, whatever gate or debug file made it: the gate first so a
// half-done removal never keeps it writing, then the title folder, then every /atmosphere/
// openpak-fetchd* entry (gates, .log/.log.1, .running, the state folder), the hosts backups
// (<file>.openpak-prev, .openpak-tmp) it keeps next to the files it rewrote, and its ip redirect
// rules (/atmosphere/config/openpak/ip_redirects.txt).
static bool fetchd_wipe(void) {
    // The ip redirect rules fetchd writes for the boot package's bsd mitm go with it.
    bool ok=erase(FETCHD_GATE) && erase(FETCHD_FLAG) && erase(FETCHD_NSP) && erase_tree(FETCHD_DIR,0) && erase_tree(FETCHD_OLD_DIR,0) &&
            erase("/atmosphere/config/openpak/ip_redirects.txt") && erase("/atmosphere/config/openpak/ip_redirects.txt.tmp");
    const char *dirs[]={"/atmosphere","/atmosphere/hosts"};
    for(int i=0;i<2;++i) {
        char full[512];path(full,dirs[i]);
        DIR *d=opendir(full);if(!d)continue;
        // Collect first, erase after: removing while reading a directory skips entries on FAT.
        char names[48][64];int n=0;
        for(struct dirent *e;n<48 && (e=readdir(d));) {
            bool mine=i==0?!strncmp(e->d_name,"openpak-fetchd",14)
                          :has_suffix(e->d_name,".openpak-prev")||has_suffix(e->d_name,".openpak-tmp");
            if(mine && strlen(e->d_name)<64)snprintf(names[n++],64,"%.63s",e->d_name);
        }
        closedir(d);
        for(int j=0;j<n;++j) { char p[512];snprintf(p,sizeof(p),"%s/%s",dirs[i],names[j]);if(!erase_tree(p,0))ok=false; }
    }
    return ok;
}
static bool fetchd_present(void) {
    return exists(FETCHD_DIR) || exists(FETCHD_OLD_DIR) || exists(FETCHD_GATE) || exists("/atmosphere/openpak-fetchd");
}

// True when fetchd is installed, gated on and has run lately: it keeps the hosts block current by
// itself, so the NRO need not tell the player to re-apply. The log's mtime is the only evidence
// (it grows every cycle, whatever the outcome), so a cycle that was refused counts too.
bool openpak_fetchd_active(void) {
    char full[512];struct stat st;
    if(!exists(FETCHD_NSP)||!exists(FETCHD_GATE)||exists(FETCHD_STOP))return false;
    path(full,FETCHD_LOG);
    if(stat(full,&st))return false;
    time_t now=time(NULL);
    return now>=st.st_mtime && now-st.st_mtime<=FETCHD_FRESH_SECONDS;
}

bool openpak_fetchd_install(char *note,int len) {
    note[0]='\0';
    bool ok=false,fresh=!fetchd_present();
    size_t n=0;uint8_t *nsp=NULL;
    const char *failure="Could not read the hosts updater";
    if(!recover_file(FETCHD_NSP)) { failure="Could not recover the hosts updater";goto done; }
    nsp=read_file(ASSET "system/openpak-fetchd.nsp",&n,true);
    if(!nsp)goto done;
    // The bytes are checked against the recorded hash before anything is written; replace_file
    // then writes a temp file, reads it back against these same bytes and renames it into place.
    failure="The hosts updater in this build does not match its recorded hash; not installed";
    if(n<16 || memcmp(nsp,"PFS0",4) || !fingerprint(nsp,n,OPENPAK_FETCHD_SHA256))goto done;
    failure="Could not install the hosts updater";
    if(!erase(FETCHD_STOP))goto done;                    // a stale stop file would end it at once
    if(!replace_file(FETCHD_NSP,nsp,n))goto done;
    if(!erase_tree(FETCHD_OLD_DIR,0))goto done;          // OQB: nunca dos copias
    if(!exists(FETCHD_FLAG) && !write_file(FETCHD_FLAG,"",0))goto done;
    if(!exists(FETCHD_GATE) && !write_file(FETCHD_GATE,"",0))goto done;   // last: it arms the writes
    ok=true;
done:
    free(nsp);
    if(!ok) {
        snprintf(note,len,"%s; redirects stay as selected.",failure);
        if(fresh)fetchd_wipe();                           // never half an install
    }
    return ok;
}

static uint32_t home_settings_feature_mask(const openpak_home_settings *st) {
    if (!st) return 0x3Du;
    uint32_t m = 0;
    if (st->badges)          m |= (1u << 0);
    if (st->event_tags)      m |= (1u << 2);
    if (st->update_badges)   m |= (1u << 3);
    if (st->supported_marks) m |= (1u << 4);
    if (st->friends)         m |= (1u << 5);
    return m;
}

static void push_live_home_feature_flags(uint32_t mask) {
#if defined(__SWITCH__) && !defined(OPENPAK_HOST_TEST)
    Service srv;
    if (R_SUCCEEDED(smGetService(&srv, "sfdnsres"))) {
        struct {
            uint64_t title_id;
            uint32_t players;
            uint8_t  friends;
            uint8_t  flags;
            uint16_t min_ver;
        } sentinel;
        sentinel.title_id = 0;
        sentinel.players  = mask;
        sentinel.friends  = 0;
        sentinel.flags    = 0x80u; /* SentinelConfigOnly: instant zero-reboot live toggle */
        sentinel.min_ver  = 0;
        serviceDispatch(&srv, 65002,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { &sentinel, sizeof(sentinel) } },
        );
        serviceClose(&srv);
    }
#else
    (void)mask;
#endif
}

static void clear_live_online_badges(void) {
#if defined(__SWITCH__) && !defined(OPENPAK_HOST_TEST)
    Service srv;
    if (R_SUCCEEDED(smGetService(&srv, "sfdnsres"))) {
        u32 dummy = 0;
        serviceDispatch(&srv, 65002,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { &dummy, 0 } },
        );
        serviceClose(&srv);
    }
#endif
}

void openpak_home_settings_defaults(openpak_home_settings *out) {
    if (!out) return;
    out->badges          = true;
    out->friends         = true;
    out->event_tags      = true;
    out->update_badges   = true;
    out->supported_marks = true;
    out->toasts          = true;
    out->home_theme      = OPENPAK_HOME_THEME_CLASSIC;
}

static bool parse_hs_bool(const char *v, bool cur) {
    if (!v || !*v) return cur;
    if (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on")) return true;
    if (!strcmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off")) return false;
    return cur;
}

void openpak_home_settings_load(openpak_home_settings *out) {
    if (!out) return;
    openpak_home_settings_defaults(out);
    if (exists(FETCHD_NOBADGES)) {
        out->badges          = false;
        out->friends         = false;
        out->event_tags      = false;
        out->update_badges   = false;
        out->supported_marks = false;
        out->toasts          = false;
    }
    size_t n = 0;
    uint8_t *raw = read_file(HOME_SETTINGS_LIVE, &n, false);
    if (!raw) return;
    const char *p = (const char *)raw;
    const char *end = p + n;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t len = eol ? (size_t)(eol - p) : (size_t)(end - p);
        char line[128];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = eol ? eol + 1 : end;
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
            line[--len] = '\0';
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = s, *ke = eq;
        while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
        char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        if (!strcasecmp(k, "badges")) out->badges = parse_hs_bool(v, out->badges);
        else if (!strcasecmp(k, "friends")) out->friends = parse_hs_bool(v, out->friends);
        else if (!strcasecmp(k, "event_tags")) out->event_tags = parse_hs_bool(v, out->event_tags);
        else if (!strcasecmp(k, "update_badges")) out->update_badges = parse_hs_bool(v, out->update_badges);
        else if (!strcasecmp(k, "supported_marks")) out->supported_marks = parse_hs_bool(v, out->supported_marks);
        else if (!strcasecmp(k, "toasts")) out->toasts = parse_hs_bool(v, out->toasts);
        else if (!strcasecmp(k, "home_theme")) {
            if (!strcasecmp(v, "classic") || !strcmp(v, "0")) out->home_theme = OPENPAK_HOME_THEME_CLASSIC;
            else if (!strcasecmp(v, "midnight") || !strcmp(v, "1")) out->home_theme = OPENPAK_HOME_THEME_MIDNIGHT;
            else if (!strcasecmp(v, "neon") || !strcmp(v, "2")) out->home_theme = OPENPAK_HOME_THEME_NEON;
            else if (!strcasecmp(v, "stock") || !strcmp(v, "3")) out->home_theme = OPENPAK_HOME_THEME_STOCK;
        }
    }
    free(raw);
}

bool openpak_home_settings_save(const openpak_home_settings *st) {
    if (!st) return false;
    static const char *const themes[4] = { "classic", "midnight", "neon", "stock" };
    int t = st->home_theme;
    if (t < 0 || t > 3) t = 0;
    char buf[384];
    int n = snprintf(buf, sizeof(buf),
        "# OpenPak Switch HOME preferences (managed by Switch Patcher)\n"
        "badges=%d\n"
        "friends=%d\n"
        "event_tags=%d\n"
        "update_badges=%d\n"
        "supported_marks=%d\n"
        "toasts=%d\n"
        "home_theme=%s\n",
        st->badges ? 1 : 0,
        st->friends ? 1 : 0,
        st->event_tags ? 1 : 0,
        st->update_badges ? 1 : 0,
        st->supported_marks ? 1 : 0,
        st->toasts ? 1 : 0,
        themes[t]);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return false;
    if (!replace_file(HOME_SETTINGS_LIVE, buf, (size_t)n)) return false;
    uint32_t mask = home_settings_feature_mask(st);
    if (mask == 0 && !st->toasts) {
        if (!exists(FETCHD_NOBADGES)) write_file(FETCHD_NOBADGES, "", 0);
    } else {
        erase(FETCHD_NOBADGES);
    }
    return true;
}

bool openpak_home_settings_apply_live(const openpak_home_settings *st, bool *theme_changed) {
    if (theme_changed) *theme_changed = false;
    if (!st) return false;
    openpak_home_settings prev;
    openpak_home_settings_load(&prev);
    bool tchanged = (prev.home_theme != st->home_theme);
    if (!openpak_home_settings_save(st)) return false;
    if (tchanged) {
        if (!qlaunch_brand_install_theme(st->home_theme)) return false;
        if (theme_changed) *theme_changed = true;
    }
    push_live_home_feature_flags(home_settings_feature_mask(st));
    return true;
}

bool openpak_online_badges_enabled(void) {
    openpak_home_settings st;
    openpak_home_settings_load(&st);
    return home_settings_feature_mask(&st) != 0 || st.toasts;
}

bool openpak_online_badges_set(bool enabled) {
    openpak_home_settings st;
    openpak_home_settings_load(&st);
    if (enabled) {
        if (home_settings_feature_mask(&st) == 0) {
            st.badges = true;
            st.friends = true;
            st.event_tags = true;
            st.update_badges = true;
            st.supported_marks = true;
            st.toasts = true;
        }
        return openpak_home_settings_apply_live(&st, NULL);
    }
    st.badges = false;
    st.friends = false;
    st.event_tags = false;
    st.update_badges = false;
    st.supported_marks = false;
    st.toasts = false;
    clear_live_online_badges();
    return openpak_home_settings_save(&st);
}

bool openpak_fetchd_remove(char *note,int len) {
    note[0]='\0';
    clear_live_online_badges();
    erase(HOME_SETTINGS_LIVE);
    { char dir[512]; path(dir, "/atmosphere/config/openpak"); rmdir(dir); }
    if(fetchd_wipe())return true;
    snprintf(note,len,"Could not remove all of the hosts updater; delete " FETCHD_DIR " and /atmosphere/openpak-fetchd* by hand.");
    return false;
}

#ifdef OPENPAK_INSPECTOR
#include "inspection.h"
SdCheck inspect_stock(void) {
    size_t n=0;
    uint8_t *p=read_file(PACKAGE,&n,false);
    SdCheck c={CHECK_FIX,"Atmosphere",PACKAGE,"Missing or unreadable stock package.",
        "Check the SD card. Restore official Atmosphere 1.12.3 (5a18bc2f0)."};
    if(p && n!=PACKAGE_SIZE)c.detail="The file is the wrong size.";
    else if(p && fingerprint(p,n,STOCK_SHA256)) {
        c.level=CHECK_OK;c.detail="Verified Atmosphere 1.12.3 (5a18bc2f0).";c.advice="Leave this file in place.";
    } else if(p && fingerprint(p,n,"04fe3d5f457ec25f93921a2337c94ad7918e90ca141312be6272009c22005dae"))
        c.detail="Atmosphere 1.12.2 is still on the SD card.";
    else if(p)c.detail="The SD file does not match the supported release.";
    free(p);return c;
}

SdCheck inspect_package(void) {
    SdCheck c={CHECK_INFO,"OpenPak package",OPENPAK_PACKAGE,"No OpenPak boot package found.",
        "For first setup, follow the Switch guide and use the Boot zip."};
    if(!exists(OPENPAK_PACKAGE))return c;
    size_t n=0;
    uint8_t *p=read_file(OPENPAK_PACKAGE,&n,false);
    bool current=p && fingerprint(p,n,"5427a1350a12fe23ecf977c8e549295d84f3e44270fedd2e62f6fc782ec8d198");
    free(p);
    if(current) {
        c.level=CHECK_OK;c.detail="Matches the current OpenPak boot package.";c.advice="No change needed.";
    } else {
        c.level=CHECK_REVIEW;
        c.detail=openpak_package_outdated()?"An older OpenPak package is installed.":"Unknown build or unreadable package.";
        c.advice="Back it up. Reapply OpenPak in Switch Patcher. Keep the stock file.";
    }
    return c;
}

static bool mem_contains(const uint8_t *hay, size_t hn, const char *needle) {
    size_t nl = strlen(needle);
    if (!nl || hn < nl) return false;
    for (size_t i = 0; i + nl <= hn; ++i) {
        if (!memcmp(hay + i, needle, nl)) return true;
    }
    return false;
}

SdCheck inspect_boot(void) {
    SdCheck c={CHECK_INFO,"Hekate",BOOT,"No Hekate Launch menu or More configs entry found yet.",
        "Switch Patcher can add an OpenPak Launch entry or set up Hekate More configs automatically."};
    bool has_openpak_ini = false;
    if(exists(OPENPAK_INI)) {
        size_t on = 0;
        uint8_t *ob = read_file(OPENPAK_INI, &on, false);
        if(ob && hekate_text_ok(ob, on) && mem_contains(ob, on, "package3-openpak")) {
            has_openpak_ini = true;
        }
        free(ob);
    }
    if(!exists(BOOT)) {
        if(has_openpak_ini) {
            c.level = CHECK_OK;
            c.path = OPENPAK_INI;
            c.detail = "OpenPak More configs entry is ready (hekate_ipl.ini not required).";
            c.advice = "Start OpenPak from Hekate -> More configs -> OpenPak.";
        }
        return c;
    }
    size_t n = 0;
    uint8_t *live = read_file(BOOT, &n, false);
    if(!live || !hekate_text_ok(live, n)) {
        free(live);
        c.level = CHECK_FIX;
        c.detail = "hekate_ipl.ini is unreadable, contains NUL bytes, or exceeds 64 KiB.";
        c.advice = "Back up hekate_ipl.ini or choose More configs only in Switch Patcher.";
        return c;
    }
    bool has_block = mem_contains(live, n, OPENPAK_BOOT_BEGIN);
    free(live);
    c.level = CHECK_OK;
    if(has_block) {
        c.detail = "OpenPak Launch entry is configured in hekate_ipl.ini.";
        c.advice = "Your other Hekate entries stay untouched.";
    } else if(has_openpak_ini) {
        c.detail = "hekate_ipl.ini is untouched; OpenPak More configs entry is ready.";
        c.advice = "Start OpenPak from Hekate -> More configs -> OpenPak, or add a Launch entry in Switch Patcher.";
    } else {
        c.detail = "Valid hekate_ipl.ini detected (Switch Patcher can append OpenPak without editing existing entries).";
        c.advice = "Choose Launch menu or More configs in Switch Patcher.";
    }
    return c;
}

SdCheck inspect_overlay(void) {
    SdCheck c={CHECK_OK,"Certificates",STORE,"No conflicting certificate overlay detected.",
        "Keep all originals in /switch/openpak/system."};
    if(!managed_or_original(STORE,STATE "/certificate.managed",STATE "/certificate.original",STATE "/certificate.absent")
       && !openpak_store_file_is_ours()) {
        c.level=CHECK_FIX;c.detail="Certificate overlay changed or unreadable.";
        c.advice="Back it up. Undo changes with the tool that made them, then retry.";
    } else if(exists(STORE) && !openpak_store_file_is_ours()) {
        c.level=CHECK_REVIEW;c.detail="Another certificate overlay is present.";
        c.advice="Verify its owner and keep a backup before switching networks.";
    }
    return c;
}
#endif

#ifdef OQB_UPDATER
/* OQB Updater: lo de openpak_system_install que no toca el arranque. El package3 con los parches
   de OpenPak ya viene en el pack, así que aquí no se arma package3-openpak, no se cambia
   hekate_ipl.ini, ni se tocan HOC, patches.ini ni el Álbum. La marca del HOME sí se pone: es un
   archivo para las dos NAND y la lee nuestro Atmosphère, solo en la que tiene OpenPak activo. */
bool openpak_oqb_install(char *err,int errlen) {
    bool ok=false;
    uint8_t *source=NULL,*ca=NULL,*store=NULL;
    size_t sn=0,cn=0,outn=0;
    const char *failure="Could not recover interrupted system setup";
    if(!recover_file(STORE))goto done;
    failure="Another tool's certificate overlay is in place; it was left alone";
    if(!managed_or_original(STORE,STATE "/certificate.managed",STATE "/certificate.original",STATE "/certificate.absent")
       && !openpak_store_file_is_ours())goto done;
    failure="Could not read the system certificates";
    source=system_store(&sn);ca=read_file(ASSET "ca.der",&cn,true);
    if(!source||!ca)goto done;
    if(openpak_store_is_ours(source,sn,ca,cn)) { store=source;outn=sn;source=NULL; }
    else if(!openpak_store_replace(source,sn,ca,cn,&store,&outn))goto done;
    failure="Could not prepare fallback client certificate";
    if(!client_cert_install())goto done;
    failure="Could not back up system setup";
    if(!exists(STATE "/certificate.original") && !exists(STATE "/certificate.absent") &&
       exists(STORE) && openpak_store_file_is_ours() &&
       !write_file(STATE "/certificate.absent","",0))goto done;
    if(!backup(STORE,STATE "/certificate.original",STATE "/certificate.absent"))goto done;
    failure="Could not record system setup";
    if(!write_file(STATE "/certificate.managed",store,outn))goto done;
    failure="Could not save the certificate overlay";
    if(!replace_file(STORE,store,outn) || !erase(CACHE))goto done;
    qlaunch_brand_install();                              // solo es el aspecto: si falla, se sigue
    ok=true;
done:
    free(source);free(ca);free(store);
    if(!ok)snprintf(err,errlen,"%s",failure);
    return ok;
}

/* OpenPak Rewards: lo que abre la estrella del HOME, en el lugar de GameShare. Va solo en la NAND
   con OpenPak. Si en contents/ hay otro reemplazo de GameShare, es del usuario y manda el suyo. */
bool openpak_oqb_rewards_install(void) {
    const int por_lado=oqb_por_lado;
    oqb_por_lado=0;
    const bool ajeno=exists(REWARDS_DIR);
    oqb_por_lado=por_lado;
    if(ajeno)return true;
    /* Una versión anterior nuestra se cambia entera; lo que no es nuestro no se toca. */
    return rewards_remove() && rewards_install();
}
bool openpak_oqb_rewards_remove(void) { return rewards_remove(); }

/* La marca del HOME, cuando ya no la usa ninguna de las dos NAND. */
bool openpak_oqb_marca_quitar(void) { return qlaunch_brand_remove(); }

bool openpak_oqb_remove(char *err,int errlen) {
    if(!recover_file(STORE)) { snprintf(err,errlen,"Could not recover interrupted system setup");return false; }
    if(!exists(STATE "/certificate.original") && !exists(STATE "/certificate.absent") &&
       !exists(STATE "/certificate.managed") && !exists(CLIENT_CERT_LIVE) && !exists(CLIENT_KEY_LIVE))return true;
    if(!managed_or_original(STORE,STATE "/certificate.managed",STATE "/certificate.original",STATE "/certificate.absent")
       && !openpak_store_file_is_ours()) {
        snprintf(err,errlen,"Certificate overlay changed by another tool; left alone");return false;
    }
    if(!restore(STORE,STATE "/certificate.original",STATE "/certificate.absent") || !erase(CACHE)) {
        snprintf(err,errlen,"Could not restore system setup; originals kept");return false;
    }
    const char *files[]={"certificate.original","certificate.absent","certificate.managed"};
    for(size_t i=0;i<sizeof(files)/sizeof(files[0]);++i) { char p[256];snprintf(p,sizeof(p),STATE "/%s",files[i]);if(!erase(p)) { snprintf(err,errlen,"Restored system; could not remove backup metadata");return false; } }
    if(!client_cert_remove()) { snprintf(err,errlen,"Restored system; could not remove fallback client certificate");return false; }
    return true;
}

/* Si la consola corre en emuMMC: 1 sí, 0 no, -1 no se sabe. */
int openpak_oqb_on_emummc(void) { return on_emummc(); }
#endif
