// xbox_smp.h -- BLE Security Manager, initiator side: LE legacy Just Works
// pairing with bonding, the mode Xbox controllers accept (docs/XBOXBT.md).
//
// Order of events, which the caller drives:
//   1. xboxSmpStart() queues the Pairing Request; feed replies to xboxSmpRx().
//   2. XBS_WAIT_ENC: the short-term key is ready. The caller encrypts the link
//      with it (RAND and EDIV zero) and reports success with
//      xboxSmpEncrypted().
//   3. The pad distributes its long-term key over the encrypted link, then we
//      distribute ours. XBS_DONE: key.* is what a bond has to store.
//
// The short-term key dies with the link. Storing it instead of the distributed
// key is a bond the pad does not recognise on the next connection.
//
// Every multi-octet value is in wire order (least significant octet first).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// ---- crypto toolbox (Core Spec Vol 3 Part H 2.2), exposed for the tests ----

void xboxSmpE(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
// preq / pres include their opcode octet.
void xboxSmpC1(const uint8_t k[16], const uint8_t r[16], const uint8_t preq[7],
	       const uint8_t pres[7], uint8_t iat, const uint8_t ia[6],
	       uint8_t rat, const uint8_t ra[6], uint8_t out[16]);
// r1 = the responder's random, r2 = the initiator's.
void xboxSmpS1(const uint8_t k[16], const uint8_t r1[16], const uint8_t r2[16],
	       uint8_t out[16]);

// Pairing Failed reasons this module reports, besides the pad's own.
#define XBS_ERR_AUTH_REQ 0x03u
#define XBS_ERR_CONFIRM 0x04u
#define XBS_ERR_NOT_SUPPORTED 0x05u
#define XBS_ERR_KEY_SIZE 0x06u
#define XBS_ERR_UNSPECIFIED 0x08u
#define XBS_ERR_INVALID 0x0Au

#define XBS_PDU_MAX 17u

typedef enum {
	XBS_IDLE = 0,
	XBS_WAIT_RSP,
	XBS_WAIT_CONFIRM,
	XBS_WAIT_RANDOM,
	XBS_WAIT_ENC,
	XBS_WAIT_KEYS,
	XBS_DONE,
	XBS_FAILED,
} xbox_smp_state_t;

// The pad's distributed keys.
typedef struct {
	uint8_t ltk[16];
	uint8_t rand[8];
	uint16_t ediv;
} xbox_smp_key_t;

typedef struct {
	uint8_t len;
	uint8_t data[XBS_PDU_MAX];
} xbox_smp_pdu_t;

typedef struct {
	xbox_smp_state_t state;
	uint8_t fail_reason;
	uint8_t iat, rat;
	uint8_t ia[6], ra[6];
	uint8_t preq[7], pres[7];
	uint8_t mrand[16], sconfirm[16];
	uint8_t stk[16];
	uint8_t key_size;
	uint8_t want; // key PDUs still due from the pad (bit = opcode - 6)
	xbox_smp_key_t key;
	uint8_t qh, qt;
	xbox_smp_pdu_t q[5];
} xbox_smp_t;

// ia / ra: our and the pad's address as used in the CONNECT_IND.
void xboxSmpStart(xbox_smp_t *s, uint8_t iat, const uint8_t ia[6], uint8_t rat,
		  const uint8_t ra[6]);
void xboxSmpRx(xbox_smp_t *s, const uint8_t *pdu, uint16_t len);
void xboxSmpEncrypted(xbox_smp_t *s);
// Next PDU to send on L2CAP CID 6; false when there is none.
bool xboxSmpPop(xbox_smp_t *s, xbox_smp_pdu_t *out);
