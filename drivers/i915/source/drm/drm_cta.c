/* SPDX-License-Identifier: MIT */
/*
 * FreeBSD DRM CTA-861 packet codec. The public frame descriptions remain
 * those of the imported drivers. The byte layout is shared between the
 * transmit and receive paths. No allocation, alignment or sleep requirement.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/endian.h>
#include <sys/bus.h>
#include <drm/display/drm_cta.h>

void
drm_cta_avi_init(struct hdmi_avi_infoframe *a)
{
	*a = (struct hdmi_avi_infoframe) {
		.type = HDMI_INFOFRAME_TYPE_AVI, .version = 2, .length = HDMI_AVI_INFOFRAME_SIZE
	};
}

int
drm_cta_spd_init(struct hdmi_spd_infoframe *s, const char *maker, const char *name)
{
	*s = (struct hdmi_spd_infoframe) {
		.type = HDMI_INFOFRAME_TYPE_SPD, .version = 1, .length = HDMI_SPD_INFOFRAME_SIZE
	};
	memcpy(s->vendor, maker, strnlen(maker, sizeof(s->vendor)));
	memcpy(s->product, name, strnlen(name, sizeof(s->product)));
	return 0;
}

int
drm_cta_vendor_init(struct hdmi_vendor_infoframe *v)
{
	*v = (struct hdmi_vendor_infoframe) {
		.type = HDMI_INFOFRAME_TYPE_VENDOR, .version = 1, .length = HDMI_VENDOR_INFOFRAME_SIZE,
		.oui = HDMI_IEEE_OUI, .s3d_struct = HDMI_3D_STRUCTURE_INVALID
	};
	return 0;
}

int
drm_cta_hdr_init(struct hdmi_drm_infoframe *h)
{
	*h = (struct hdmi_drm_infoframe) {
		.type = HDMI_INFOFRAME_TYPE_DRM, .version = 1, .length = HDMI_DRM_INFOFRAME_SIZE
	};
	return 0;
}

static int
vendor_size(const struct hdmi_vendor_infoframe *v)
{
	if (v->s3d_struct == HDMI_3D_STRUCTURE_INVALID)
		return v->vic ? 5 : 4;
	return 5 + (v->s3d_struct >= HDMI_3D_STRUCTURE_SIDE_BY_SIDE_HALF);
}

static bool
vendor_valid(const struct hdmi_vendor_infoframe *v)
{
	return v->type == HDMI_INFOFRAME_TYPE_VENDOR && v->version == 1 && v->oui == HDMI_IEEE_OUI &&
	    (!v->vic || v->s3d_struct == HDMI_3D_STRUCTURE_INVALID) &&
	    v->length == vendor_size(v);
}

int
drm_cta_vendor_check(struct hdmi_vendor_infoframe *v)
{
	v->length = vendor_size(v);
	return vendor_valid(v) ? 0 : -EINVAL;
}

int
drm_cta_avi_check(const struct hdmi_avi_infoframe *a)
{
	return a->type == HDMI_INFOFRAME_TYPE_AVI && a->version == 2 &&
	    a->picture_aspect <= HDMI_PICTURE_ASPECT_16_9 &&
	    a->length == HDMI_AVI_INFOFRAME_SIZE ? 0 : -EINVAL;
}

int
drm_cta_hdr_check(const struct hdmi_drm_infoframe *h)
{
	return h->type == HDMI_INFOFRAME_TYPE_DRM && h->version == 1 &&
	    h->length == HDMI_DRM_INFOFRAME_SIZE ? 0 : -EINVAL;
}

int
drm_cta_spd_check(const struct hdmi_spd_infoframe *s)
{
	return s->type == HDMI_INFOFRAME_TYPE_SPD && s->version == 1 &&
	    s->length == HDMI_SPD_INFOFRAME_SIZE ? 0 : -EINVAL;
}

/* HDR static metadata is also sent without HDMI framing in DP SDP. */
#define HDR_WORDS(OP) \
	OP(2, display_primaries[0].x) OP(4, display_primaries[0].y) \
	OP(6, display_primaries[1].x) OP(8, display_primaries[1].y) \
	OP(10, display_primaries[2].x) OP(12, display_primaries[2].y) \
	OP(14, white_point.x) OP(16, white_point.y) \
	OP(18, max_display_mastering_luminance) \
	OP(20, min_display_mastering_luminance) OP(22, max_cll) OP(24, max_fall)

int
drm_cta_hdr_write(const struct hdmi_drm_infoframe *h, void *data, size_t n)
{
	uint8_t *p = data;

	if (drm_cta_hdr_check(h))
		return -EINVAL;
	if (n < HDMI_DRM_INFOFRAME_SIZE)
		return -ENOSPC;
	p[0] = h->eotf;
	p[1] = h->metadata_type;
#define PUT_WORD(pos, field) le16enc(p + (pos), h->field);
	HDR_WORDS(PUT_WORD)
#undef PUT_WORD
	return 0;
}

int
drm_cta_hdr_read(struct hdmi_drm_infoframe *h, const void *data, size_t n)
{
	const uint8_t *p = data;

	if (n < HDMI_DRM_INFOFRAME_SIZE)
		return -EINVAL;
	drm_cta_hdr_init(h);
	h->eotf = p[0] & 7;
	h->metadata_type = p[1] & 7;
#define GET_WORD(pos, field) h->field = le16dec(p + (pos));
	HDR_WORDS(GET_WORD)
#undef GET_WORD
	return 0;
}

/* Each tuple is payload offset, bit position, field mask and member. */
#define AVI_BITS(OP) \
	OP(0, 0, 3, avi.scan_mode) OP(0, 5, 3, avi.colorspace) \
	OP(1, 0, 15, avi.active_aspect) OP(1, 4, 3, avi.picture_aspect) \
	OP(1, 6, 3, avi.colorimetry) OP(2, 0, 3, avi.nups) \
	OP(2, 2, 3, avi.quantization_range) OP(2, 4, 7, avi.extended_colorimetry) \
	OP(2, 7, 1, avi.itc) OP(3, 0, 127, avi.video_code) \
	OP(4, 0, 15, avi.pixel_repeat) OP(4, 4, 3, avi.content_type) \
	OP(4, 6, 3, avi.ycc_quantization_range)
#define AUDIO_BITS(OP) \
	OP(0, 4, 15, audio.coding_type) OP(1, 0, 3, audio.sample_size) \
	OP(1, 2, 7, audio.sample_frequency) OP(2, 0, 31, audio.coding_type_ext) \
	OP(3, 0, 255, audio.channel_allocation) OP(4, 3, 15, audio.level_shift_value) \
	OP(4, 7, 1, audio.downmix_inhibit)

static uint8_t
checksum(const uint8_t *p, size_t n)
{
	uint8_t sum = 0;

	while (n--)
		sum -= *p++;
	return sum;
}

static bool
packet_valid(const union hdmi_infoframe *f)
{
	switch (f->any.type) {
	case HDMI_INFOFRAME_TYPE_AVI:
		return drm_cta_avi_check(&f->avi) == 0;
	case HDMI_INFOFRAME_TYPE_DRM:
		return drm_cta_hdr_check(&f->drm) == 0;
	case HDMI_INFOFRAME_TYPE_SPD:
		return drm_cta_spd_check(&f->spd) == 0;
	case HDMI_INFOFRAME_TYPE_VENDOR:
		return vendor_valid(&f->vendor.hdmi);
	case HDMI_INFOFRAME_TYPE_AUDIO:
		return f->audio.version == 1 && f->audio.length == HDMI_AUDIO_INFOFRAME_SIZE;
	default:
		return false;
	}
}

ssize_t
drm_cta_encode(const union hdmi_infoframe *f, void *buffer, size_t capacity)
{
	const struct hdmi_vendor_infoframe *v = &f->vendor.hdmi;
	uint8_t *b = buffer, *p;
	size_t n = HDMI_INFOFRAME_HEADER_SIZE + f->any.length;

	if (!packet_valid(f))
		return -EINVAL;
	if (capacity < n)
		return -ENOSPC;
	memset(b, 0, capacity);
	b[0] = f->any.type;
	b[1] = f->any.version;
	b[2] = f->any.length;
	p = b + HDMI_INFOFRAME_HEADER_SIZE;
#define PUT_BITS(i, shift, mask, member) p[i] |= (f->member & (mask)) << (shift);
	switch (b[0]) {
	case HDMI_INFOFRAME_TYPE_AVI:
		AVI_BITS(PUT_BITS)
		if (p[1] & 15)
			p[0] |= 16;
		if (f->avi.top_bar || f->avi.bottom_bar)
			p[0] |= 8;
		if (f->avi.left_bar || f->avi.right_bar)
			p[0] |= 4;
		le16enc(p + 5, f->avi.top_bar);
		le16enc(p + 7, f->avi.bottom_bar);
		le16enc(p + 9, f->avi.left_bar);
		le16enc(p + 11, f->avi.right_bar);
		break;
	case HDMI_INFOFRAME_TYPE_AUDIO:
		AUDIO_BITS(PUT_BITS)
		if (f->audio.channels)
			p[0] |= (f->audio.channels - 1) & 7;
		break;
	case HDMI_INFOFRAME_TYPE_SPD:
		memcpy(p, f->spd.vendor, 8);
		memcpy(p + 8, f->spd.product, 16);
		p[24] = f->spd.sdi;
		break;
	case HDMI_INFOFRAME_TYPE_DRM:
		if (drm_cta_hdr_write(&f->drm, p, f->any.length))
			return -EINVAL;
		break;
	case HDMI_INFOFRAME_TYPE_VENDOR:
		le16enc(p, HDMI_IEEE_OUI);
		if (v->vic) {
			p[3] = 0x20;
			p[4] = v->vic;
		} else if (v->s3d_struct != HDMI_3D_STRUCTURE_INVALID) {
			p[3] = 0x40;
			p[4] = (v->s3d_struct & 15) << 4;
			if (v->length == 6)
				p[5] = v->s3d_ext_data << 4;
		}
		break;
	}
#undef PUT_BITS
	b[3] = checksum(b, n);
	return n;
}

ssize_t
drm_cta_pack(union hdmi_infoframe *f, void *buffer, size_t capacity)
{
	if (f->any.type == HDMI_INFOFRAME_TYPE_VENDOR)
		f->vendor.hdmi.length = vendor_size(&f->vendor.hdmi);
	return drm_cta_encode(f, buffer, capacity);
}

static int
read_vendor(struct hdmi_vendor_infoframe *v, const uint8_t *p, unsigned n)
{
	if (n < 4 || n > 6 || le16dec(p) != HDMI_IEEE_OUI || p[2])
		return -EINVAL;
	drm_cta_vendor_init(v);
	v->length = n;
	switch (p[3] >> 5) {
	case 0:
		return n == 4 ? 0 : -EINVAL;
	case 1:
		if (n != 5)
			return -EINVAL;
		v->vic = p[4];
		return 0;
	case 2:
		if (n < 5)
			return -EINVAL;
		v->s3d_struct = p[4] >> 4;
		if (v->s3d_struct >= HDMI_3D_STRUCTURE_SIDE_BY_SIDE_HALF) {
			if (n != 6)
				return -EINVAL;
			v->s3d_ext_data = p[5] >> 4;
		}
		return 0;
	default:
		return -EINVAL;
	}
}

int
drm_cta_decode(union hdmi_infoframe *out, const void *buffer, size_t capacity)
{
	const uint8_t *b = buffer, *p;
	union hdmi_infoframe decoded = { 0 }, *f = &decoded;
	size_t n;

	if (capacity < HDMI_INFOFRAME_HEADER_SIZE)
		return -EINVAL;
	n = b[2];
	if (capacity - HDMI_INFOFRAME_HEADER_SIZE < n ||
	    b[1] != (b[0] == HDMI_INFOFRAME_TYPE_AVI ? 2 : 1) ||
	    checksum(b, HDMI_INFOFRAME_HEADER_SIZE + n))
		return -EINVAL;
	p = b + HDMI_INFOFRAME_HEADER_SIZE;
	f->any.type = b[0];
	f->any.version = b[1];
	f->any.length = n;
#define GET_BITS(i, shift, mask, member) f->member = (p[i] >> (shift)) & (mask);
	switch (b[0]) {
	case HDMI_INFOFRAME_TYPE_AVI:
		if (n != HDMI_AVI_INFOFRAME_SIZE)
			return -EINVAL;
		AVI_BITS(GET_BITS)
		if (p[0] & 8) {
			f->avi.top_bar = le16dec(p + 5);
			f->avi.bottom_bar = le16dec(p + 7);
		}
		if (p[0] & 4) {
			f->avi.left_bar = le16dec(p + 9);
			f->avi.right_bar = le16dec(p + 11);
		}
		break;
	case HDMI_INFOFRAME_TYPE_AUDIO:
		if (n != HDMI_AUDIO_INFOFRAME_SIZE)
			return -EINVAL;
		AUDIO_BITS(GET_BITS)
		/* Preserve the raw channel-count field returned by DRM. */
		f->audio.channels = p[0] & 7;
		break;
	case HDMI_INFOFRAME_TYPE_SPD:
		if (n != HDMI_SPD_INFOFRAME_SIZE)
			return -EINVAL;
		/* Fixed-width wire strings need not be NUL terminated. */
		memcpy(f->spd.vendor, p, 8);
		memcpy(f->spd.product, p + 8, 16);
		f->spd.sdi = p[24];
		break;
	case HDMI_INFOFRAME_TYPE_DRM:
		if (n != HDMI_DRM_INFOFRAME_SIZE || drm_cta_hdr_read(&f->drm, p, n))
			return -EINVAL;
		break;
	case HDMI_INFOFRAME_TYPE_VENDOR:
		if (read_vendor(&f->vendor.hdmi, p, n))
			return -EINVAL;
		break;
	default:
		return -EINVAL;
	}
#undef GET_BITS
	*out = decoded;
	return 0;
}

void
drm_cta_log(const char *level, struct device *dev, const union hdmi_infoframe *f)
{
	device_t d = dev->bsddev;
	const struct hdmi_avi_infoframe *a = &f->avi;
	const struct hdmi_drm_infoframe *h = &f->drm;
	const struct hdmi_vendor_infoframe *v = &f->vendor.hdmi;

	device_printf(d, "%sCTA type %#x version %u payload %u\n",
	    level ? level : "", f->any.type, f->any.version, f->any.length);
	switch (f->any.type) {
	case HDMI_INFOFRAME_TYPE_AVI:
		device_printf(d, "AVI VIC %u space %u scan %u aspect %u/%u color %u/%u "
		    "range %u/%u IT %u content %u scale %u repeat %u bars %u %u %u %u\n",
		    a->video_code, a->colorspace, a->scan_mode, a->picture_aspect,
		    a->active_aspect, a->colorimetry, a->extended_colorimetry,
		    a->quantization_range, a->ycc_quantization_range, a->itc,
		    a->content_type, a->nups, a->pixel_repeat, a->top_bar,
		    a->bottom_bar, a->left_bar, a->right_bar);
		break;
	case HDMI_INFOFRAME_TYPE_SPD:
		device_printf(d, "SPD %.8s %.16s source %u\n",
		    f->spd.vendor, f->spd.product, f->spd.sdi);
		break;
	case HDMI_INFOFRAME_TYPE_VENDOR:
		device_printf(d, "vendor %#x VIC %u 3D %d extension %u\n",
		    v->oui, v->vic, v->s3d_struct, v->s3d_ext_data);
		break;
	case HDMI_INFOFRAME_TYPE_AUDIO:
		device_printf(d, "audio channels %u coding %u/%u size %u rate %u "
		    "allocation %#x shift %u downmix inhibit %u\n", f->audio.channels,
		    f->audio.coding_type, f->audio.coding_type_ext,
		    f->audio.sample_size, f->audio.sample_frequency,
		    f->audio.channel_allocation, f->audio.level_shift_value,
		    f->audio.downmix_inhibit);
		break;
	case HDMI_INFOFRAME_TYPE_DRM:
		device_printf(d, "HDR eotf %u metadata %u white %u,%u luminance %u..%u "
		    "CLL %u FALL %u\n", h->eotf, h->metadata_type, h->white_point.x,
		    h->white_point.y, h->min_display_mastering_luminance,
		    h->max_display_mastering_luminance, h->max_cll, h->max_fall);
		for (unsigned i = 0; i < 3; i++)
			device_printf(d, "primary %u at %u,%u\n", i,
			    h->display_primaries[i].x, h->display_primaries[i].y);
		break;
	default:
		device_printf(d, "unknown CTA infoframe\n");
	}
}
