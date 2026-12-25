#include <errno.h>
#include <string.h>

#include <avtp/acf/Can.h>
#include <avtp/acf/Ntscf.h>

#include "avtp_can.h"

int avtp_can_pack(uint8_t *buf, size_t size, const struct can_frame *frame,
		  uint64_t stream_id, uint8_t seq)
{
	Avtp_Ntscf_t *ntscf = (Avtp_Ntscf_t *)buf;
	Avtp_Can_t *can = (Avtp_Can_t *)(buf + AVTP_NTSCF_HEADER_LEN_V0);
	bool ext = frame->flags & CAN_FRAME_IDE;
	bool rtr = frame->flags & CAN_FRAME_RTR;
	/* A remote frame has a DLC but no data; send zeros so the DLC survives. */
	uint8_t data[CAN_MAX_DLC] = {0};
	uint16_t acf_len;

	if (frame->dlc > CAN_MAX_DLC || (frame->flags & CAN_FRAME_FDF)) {
		return -EINVAL;
	}
	if (size < AVTP_CAN_PDU_MAX) {
		return -ENOMEM;
	}
	if (!rtr) {
		memcpy(data, frame->data, frame->dlc);
	}

	Avtp_Can_CreateAcfMessage(can, frame->id, data, frame->dlc, false);
	/* CreateAcfMessage() guesses EFF from the ID value, which is wrong for
	 * 29-bit frames with an ID up to 0x7ff.
	 */
	Avtp_Can_SetEff(can, ext);
	Avtp_Can_SetRtr(can, rtr);
	acf_len = Avtp_AcfCommon_GetAcfMsgLengthInBytes((const Avtp_AcfCommon_t *)can);

	Avtp_Ntscf_InitV0(ntscf);
	Avtp_Ntscf_SetSequenceNum_V0(ntscf, seq);
	Avtp_Ntscf_SetStreamId_V0(ntscf, stream_id);
	Avtp_Ntscf_SetNtscfDataLength_V0(ntscf, acf_len);

	return AVTP_NTSCF_HEADER_LEN_V0 + acf_len;
}

int avtp_can_unpack(const uint8_t *buf, size_t len, struct can_frame *frame,
		    uint64_t *stream_id, uint32_t *seq)
{
	const Avtp_Ntscf_t *ntscf = (const Avtp_Ntscf_t *)buf;
	const Avtp_Can_t *can;
	uint16_t data_len;

	/* Avtp_Ntscf_IsValid() reads the first bytes before checking the size. */
	if (len < AVTP_NTSCF_HEADER_LEN_V0 || !Avtp_Ntscf_IsValid(ntscf, len)) {
		return -EBADMSG;
	}
	data_len = Avtp_Ntscf_GetNtscfDataLength(ntscf);
	can = (const Avtp_Can_t *)(buf + Avtp_Ntscf_GetHeaderLen(ntscf));

	if (!Avtp_Can_IsValid(can, data_len)) {
		return -EBADMSG;
	}
	if (Avtp_Can_IsFdf(can) ||
	    Avtp_AcfCommon_GetAcfMsgLengthInBytes((const Avtp_AcfCommon_t *)can) != data_len) {
		return -ENOTSUP;
	}

	memset(frame, 0, sizeof(*frame));
	frame->id = Avtp_Can_GetCanIdentifier(can);
	frame->dlc = Avtp_Can_GetPayloadLength(can);
	if (Avtp_Can_IsEff(can)) {
		frame->flags |= CAN_FRAME_IDE;
	} else if (frame->id > CAN_STD_ID_MASK) {
		return -EBADMSG;
	}
	if (Avtp_Can_IsRtr(can)) {
		frame->flags |= CAN_FRAME_RTR;
	} else {
		memcpy(frame->data, Avtp_Can_GetPayload(can), frame->dlc);
	}

	*stream_id = Avtp_Ntscf_GetStreamId(ntscf);
	*seq = Avtp_Ntscf_GetSequenceNum(ntscf);
	return 0;
}
