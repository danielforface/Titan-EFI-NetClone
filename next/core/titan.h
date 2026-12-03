#ifndef TITAN_H
#define TITAN_H
#include <stdint.h>
#include <stddef.h>
#define TN_MAX_SYMBOLS 255u
#define TN_MAX_K 128u
#define TN_MAX_R 127u
#define TN_MAX_SYMBOL_BYTES 1400u
#define TN_PACKET_HEADER 48u
#define TN_MAX_CHUNK (4u*1024u*1024u)
#define TN_RAW 0u
#define TN_ZERO 1u
#define TN_SPARSE 2u
#define TN_LZ4 3u
typedef struct { uint8_t mul[256][256], inv[256]; unsigned backend; } tn_gf;
typedef struct {
 uint64_t session, image_tag, chunk;
 uint32_t block;
 uint16_t symbol,k,r,length;
 uint32_t crc;
} tn_packet;
void tn_gf_init(tn_gf *g);
/* Host acceleration only in P1, explicitly gated; 0 scalar, 1 AVX2. */
int tn_gf_set_backend(tn_gf *g,unsigned backend);
int tn_fec_encode(const tn_gf *g,unsigned k,unsigned r,size_t len,const uint8_t *data,uint8_t *parity);
/* present[] has k+r entries. All symbol buffers must exist, including missing slots.
 * scratch must hold r*r+ r*r + r*len bytes (tn_fec_scratch). Returns recovered source count or -1. */
size_t tn_fec_scratch(unsigned r,size_t len);
int tn_fec_recover(const tn_gf *g,unsigned k,unsigned r,size_t len,uint8_t *symbols,uint8_t *present,void *scratch,size_t bytes);
uint32_t tn_crc32(const void *p,size_t n);
int tn_pack(uint8_t *out,size_t cap,const tn_packet *h,const uint8_t *payload);
int tn_unpack(tn_packet *h,const uint8_t *buf,size_t n);
/* Exact encoding: caller provides output >= n and scratch >= n+256KiB, 4-byte aligned. */
size_t tn_encode_scratch(size_t n);
int tn_encode_exact(const uint8_t *in,size_t n,unsigned sector,uint8_t *out,size_t cap,void *scratch,size_t scratch_len,unsigned *codec,size_t *stored);
int tn_decode(unsigned codec,const uint8_t *in,size_t n,uint8_t *out,size_t expanded);
typedef struct { uint32_t h[8]; uint64_t bytes; uint8_t buf[64]; size_t used; } tn_sha256_ctx;
void tn_sha256_init(tn_sha256_ctx *c);
void tn_sha256_update(tn_sha256_ctx *c,const void *data,size_t n);
void tn_sha256_final(tn_sha256_ctx *c,uint8_t out[32]);
void tn_sha256(const void *data,size_t n,uint8_t out[32]);
int tn_equal(const void *a,const void *b,size_t n);
/* Validated, canonical manifest; entries remain in caller-owned memory. */
#define TN_MANIFEST_HEADER 80u
#define TN_MANIFEST_ENTRY 96u
typedef struct { uint64_t bytes,chunk,count; uint32_t sector; uint8_t source[32],uuid[16]; const uint8_t *index; } tn_manifest;
typedef struct { uint64_t id,offset; uint32_t part,codec,expanded,stored; uint8_t digest[32],payload_digest[32]; } tn_object;
int tn_manifest_open(tn_manifest *m,const uint8_t *buf,size_t size);
int tn_manifest_at(const tn_manifest *m,uint64_t id,tn_object *o);
int tn_object_decode(const tn_object *o,const uint8_t *payload,size_t n,uint8_t *out,size_t cap);
/* Object receiver is caller-owned. No malloc, no firmware callbacks. */
typedef struct { uint64_t session,image,chunk; uint32_t block; uint16_t k,r,bytes,received; uint8_t *symbols,*present; } tn_rx;
int tn_rx_init(tn_rx *r,uint64_t session,uint64_t image,uint64_t chunk,uint32_t block,unsigned k,unsigned parity,unsigned bytes,uint8_t *symbols,size_t cap,uint8_t *present,size_t present_cap);
/* 1 accepted, 0 duplicate, -1 malformed/wrong session or shape. */
int tn_rx_offer(tn_rx *r,const uint8_t *packet,size_t size);
int tn_rx_finish(tn_rx *r,const tn_gf *g,void *scratch,size_t bytes);
/* State gate separate from transport; caller supplies observed write/flush/readback results. */
enum { TN_DISCOVERED,TN_AUTHORIZED,TN_RECEIVING,TN_FLUSHED,TN_VERIFIED,TN_IDENTITY_STAGED,TN_COMMITTED };
typedef struct {
 uint64_t session, target, chunks, completed, bytes; uint8_t image[32],source[32]; unsigned state;
 uint8_t *bitmap; size_t bitmap_bytes;
} tn_job;
int tn_job_begin(tn_job *j,const tn_manifest *m,const uint8_t manifest_hash[32],uint64_t session,uint64_t target,uint64_t target_size,unsigned sector,int operator_authorized,uint8_t *bits,size_t cap);
int tn_job_written(tn_job *j,uint64_t cid,int write_ok,int digest_valid);
int tn_job_flush(tn_job *j,int flush_ok);
int tn_job_verify(tn_job *j,const uint8_t readback[32]);
int tn_job_stage_identity(tn_job *j,int success);
int tn_job_commit(tn_job *j,uint64_t session,uint64_t target,const uint8_t image[32],int server_ack_verified);
/* Feedback loop operates over measured epochs. Units: bytes/sec and microseconds.
 * capacity is a calibrated upper bound; global budget covers data+parity+repair. */
typedef struct {uint64_t rate,min_rate,max_rate,stable,baseline;unsigned probing,quiet;} tn_governor;
typedef struct {uint64_t committed,interval_us,capacity;unsigned pressure_pct,loss_permyriad,repair_pct,service_us;} tn_observation;
typedef struct {uint64_t total,data,repair;} tn_budget;
int tn_governor_init(tn_governor *g,uint64_t start,uint64_t min_rate,uint64_t max_rate);
int tn_governor_step(tn_governor *g,const tn_observation *o,tn_budget *b);
#endif
