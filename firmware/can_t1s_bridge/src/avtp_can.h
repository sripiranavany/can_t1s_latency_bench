#ifndef AVTP_CAN_H
#define AVTP_CAN_H

#include <stddef.h>
#include <stdint.h>
#include <zephyr/drivers/can.h>

#define AVTP_ETHERTYPE 0x22F0

/* NTSCF header (12) + ACF-CAN header (16) + classic CAN payload (8). */
#define AVTP_CAN_PDU_MAX 36

/*
 * One classic CAN frame <-> one AVTPDU (NTSCF version 0 with one ACF-CAN
 * message). The buffers start at the AVTP header, after the Ethernet header.
 */

/* Returns the PDU length, or a negative errno. */
int avtp_can_pack(uint8_t *buf, size_t size, const struct can_frame *frame,
		  uint64_t stream_id, uint8_t seq);

/*
 * buf is untrusted; trailing bytes such as Ethernet padding are ignored.
 * Returns 0, -EBADMSG if malformed, -ENOTSUP for CAN FD or for more than one
 * ACF message per PDU.
 */
int avtp_can_unpack(const uint8_t *buf, size_t len, struct can_frame *frame,
		    uint64_t *stream_id, uint32_t *seq);

/* Returns 0, or the source line of the first failed check. */
int avtp_can_selftest(void);

#endif /* AVTP_CAN_H */
