/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

/*
 * NNIX 소프트웨어 렌더러.
 * - 스프라이트(텍스처 사각형)를 CPU로 그린다. 셰이더 효과는 그리지 않는다.
 * - 화면은 RGB 버퍼에 그린 뒤, 프레임을 낼 때 NNIX 8비트 화면(320×200, 3-3-2 팔레트)으로 줄여 낸다.
 * - 나머지 백엔드 함수는 null 백엔드를 물려받는다.
 */

#include "nnix.h"

#include "../common/backend.h"
#include "util.h"
#include "util/glm.h"
#include "video.h"

#include "sys.h"
#include "device/frame.h"

#define NNIX_W FRAME_SCREEN_WIDTH
#define NNIX_H FRAME_SCREEN_HEIGHT

struct Texture {
	TextureParams params;
	PixelRGBA8 *pixels;
};

struct Framebuffer {
	FramebufferAttachmentQueryResult attachments[FRAMEBUFFER_MAX_ATTACHMENTS];
	FramebufferAttachment outputs[FRAMEBUFFER_MAX_OUTPUTS];
	FloatRect viewport;
};

extern RendererBackend _r_backend_null;

static struct {
	bool active;
	uint8_t *indexed_screen;
	PixelRGBA8 screen[NNIX_W * NNIX_H];
	uint8_t palette[256 * 3];
	Framebuffer screen_target;
	Framebuffer *draw_target;
	Texture *quad_texture;
	Color color;
	BlendMode blend;
	char sampler_uniform;
} nnix;

/*
 * 섞기: BlendMode의 인자·연산을 그대로 계산한다(값은 0~1 float).
 */

static float blend_factor(BlendFactor f, const float src[4], const float dst[4], int ch) {
	switch(f) {
		case BLENDFACTOR_ZERO:          return 0;
		case BLENDFACTOR_ONE:           return 1;
		case BLENDFACTOR_SRC_COLOR:     return src[ch];
		case BLENDFACTOR_INV_SRC_COLOR: return 1 - src[ch];
		case BLENDFACTOR_SRC_ALPHA:     return src[3];
		case BLENDFACTOR_INV_SRC_ALPHA: return 1 - src[3];
		case BLENDFACTOR_DST_COLOR:     return dst[ch];
		case BLENDFACTOR_INV_DST_COLOR: return 1 - dst[ch];
		case BLENDFACTOR_DST_ALPHA:     return dst[3];
		case BLENDFACTOR_INV_DST_ALPHA: return 1 - dst[3];
		default:                        return 1;
	}
}

static float blend_op(BlendOp op, float s, float d) {
	switch(op) {
		case BLENDOP_SUB:     return d - s;
		case BLENDOP_REV_SUB: return s - d;
		case BLENDOP_MIN:     return min(d, s);
		case BLENDOP_MAX:     return max(d, s);
		default:              return d + s;
	}
}

static void blend_pixel(BlendMode mode, const float src[4], PixelRGBA8 *out) {
	if(mode == BLEND_NONE) {
		*out = (PixelRGBA8) {
			.r = src[0] * 255, .g = src[1] * 255, .b = src[2] * 255, .a = src[3] * 255,
		};
		return;
	}

	const float dst[4] = { out->r / 255.0f, out->g / 255.0f, out->b / 255.0f, out->a / 255.0f };
	float res[4];

	for(int ch = 0; ch < 4; ++ch) {
		bool alpha = ch == 3;
		BlendFactor sf = BLENDMODE_COMPONENT(mode, alpha ? BLENDCOMP_SRC_ALPHA : BLENDCOMP_SRC_COLOR);
		BlendFactor df = BLENDMODE_COMPONENT(mode, alpha ? BLENDCOMP_DST_ALPHA : BLENDCOMP_DST_COLOR);
		BlendOp op = BLENDMODE_COMPONENT(mode, alpha ? BLENDCOMP_ALPHA_OP : BLENDCOMP_COLOR_OP);
		float v = blend_op(op, src[ch] * blend_factor(sf, src, dst, ch), dst[ch] * blend_factor(df, src, dst, ch));
		res[ch] = clamp(v, 0.0f, 1.0f);
	}

	*out = (PixelRGBA8) {
		.r = res[0] * 255 + 0.5f, .g = res[1] * 255 + 0.5f, .b = res[2] * 255 + 0.5f, .a = res[3] * 255 + 0.5f,
	};
}

/*
 * 텍스처
 */

static Texture *nnix_texture_create(const TextureParams *params) {
	auto tex = ALLOC(Texture);
	tex->params = *params;

	if(params->width && params->height && !TEX_TYPE_IS_DEPTH(params->type)) {
		tex->pixels = ALLOC_ARRAY((size_t)params->width * params->height, PixelRGBA8);
	}

	return tex;
}

static void nnix_texture_destroy(Texture *tex) {
	if(tex) {
		mem_free(tex->pixels);
		mem_free(tex);
	}
}

static void nnix_texture_get_size(Texture *tex, uint mipmap, uint *width, uint *height) {
	if(width) {
		*width = max(1u, tex->params.width >> mipmap);
	}

	if(height) {
		*height = max(1u, tex->params.height >> mipmap);
	}
}

static void nnix_texture_get_params(Texture *tex, TextureParams *params) {
	*params = tex->params;
}

static bool nnix_texture_type_query(TextureType type, TextureFlags flags, PixmapFormat pxfmt, TextureTypeQueryResult *result) {
	// 압축 텍스처는 풀 수 없으므로 받지 않는다. 로더가 압축하지 않은 형식으로 다시 고른다
	if(TEX_TYPE_IS_COMPRESSED(type)) {
		return false;
	}

	// 8비트 RGBA·RGB·R만 직접 받는다. 나머지는 RGBA8로 바꿔서 넘기게 한다
	bool supported = pxfmt == PIXMAP_FORMAT_RGBA8 || pxfmt == PIXMAP_FORMAT_RGB8 || pxfmt == PIXMAP_FORMAT_R8;

	if(result) {
		*result = (TextureTypeQueryResult) {
			.optimal_pixmap_format = supported ? pxfmt : PIXMAP_FORMAT_RGBA8,
			.supplied_pixmap_format_supported = supported,
		};
	}

	return true;
}

static PixelRGBA8 source_pixel(const Pixmap *image, size_t index) {
	switch(image->format) {
		case PIXMAP_FORMAT_RGBA8:
			return image->data.rgba8[index];

		case PIXMAP_FORMAT_RGB8: {
			PixelRGB8 p = image->data.rgb8[index];
			return (PixelRGBA8) { .r = p.r, .g = p.g, .b = p.b, .a = 255 };
		}

		case PIXMAP_FORMAT_R8: {
			// 글꼴 등 한 채널 텍스처: 셰이더가 R을 알파로 쓴다
			uint8_t v = image->data.r8[index].r;
			return (PixelRGBA8) { .r = v, .g = v, .b = v, .a = v };
		}

		default:
			// texture_type_query가 RGBA8로 바꾸게 하므로 오지 않는다. 오면 투명으로 둔다
			return (PixelRGBA8) { };
	}
}

static void nnix_texture_fill_region(Texture *tex, uint mipmap, uint layer, uint x, uint y, const Pixmap *image) {
	if(mipmap || layer || !tex->pixels || x >= tex->params.width || y >= tex->params.height) {
		return;
	}

	uint width = min(image->width, tex->params.width - x);
	uint height = min(image->height, tex->params.height - y);
	for(uint row = 0; row < height; ++row) {
		PixelRGBA8 *dst = tex->pixels + (size_t)(y + row) * tex->params.width + x;

		for(uint col = 0; col < width; ++col) {
			dst[col] = source_pixel(image, (size_t)row * image->width + col);
		}
	}
}

static void nnix_texture_fill(Texture *tex, uint mipmap, uint layer, const Pixmap *image) {
	nnix_texture_fill_region(tex, mipmap, layer, 0, 0, image);
}

static bool nnix_texture_transfer(Texture *dst, Texture *src) {
	mem_free(dst->pixels);
	*dst = *src;
	mem_free(src);
	return true;
}

static PixelRGBA8 color_to_pixel(const Color *c) {
	return (PixelRGBA8) {
		.r = clamp(c->r, 0.0f, 1.0f) * 255 + 0.5f,
		.g = clamp(c->g, 0.0f, 1.0f) * 255 + 0.5f,
		.b = clamp(c->b, 0.0f, 1.0f) * 255 + 0.5f,
		.a = clamp(c->a, 0.0f, 1.0f) * 255 + 0.5f,
	};
}

static void fill_pixels(PixelRGBA8 *pixels, size_t count, PixelRGBA8 value) {
	for(size_t i = 0; i < count; ++i) {
		pixels[i] = value;
	}
}

static void nnix_texture_clear(Texture *tex, const Color *clr) {
	if(tex->pixels) {
		fill_pixels(tex->pixels, (size_t)tex->params.width * tex->params.height, color_to_pixel(clr));
	}
}

/*
 * 프레임버퍼. NULL은 화면이다
 */

static Framebuffer *nnix_framebuffer_create(void) {
	auto fb = ALLOC(Framebuffer);

	for(uint i = 0; i < FRAMEBUFFER_MAX_OUTPUTS; ++i) {
		fb->outputs[i] = FRAMEBUFFER_ATTACH_COLOR0 + i;
	}

	return fb;
}

static void nnix_framebuffer_destroy(Framebuffer *fb) {
	if(fb == nnix.draw_target) {
		nnix.draw_target = NULL;
	}

	mem_free(fb);
}

static void nnix_framebuffer_attach(Framebuffer *fb, Texture *tex, uint mipmap, FramebufferAttachment attachment) {
	fb->attachments[attachment] = (FramebufferAttachmentQueryResult) { .texture = tex, .miplevel = mipmap };
}

static FramebufferAttachmentQueryResult nnix_framebuffer_query_attachment(Framebuffer *fb, FramebufferAttachment attachment) {
	return fb ? fb->attachments[attachment] : (FramebufferAttachmentQueryResult) { };
}

static void nnix_framebuffer_outputs(Framebuffer *fb, FramebufferAttachment config[FRAMEBUFFER_MAX_OUTPUTS], uint8_t write_mask) {
	for(uint i = 0; i < FRAMEBUFFER_MAX_OUTPUTS; ++i) {
		if(write_mask & (1u << i)) {
			fb->outputs[i] = config[i];
		} else {
			config[i] = fb->outputs[i];
		}
	}
}

static void nnix_framebuffer_viewport(Framebuffer *fb, FloatRect vp) {
	(fb ? fb : &nnix.screen_target)->viewport = vp;
}

static void nnix_framebuffer_viewport_current(Framebuffer *fb, FloatRect *vp) {
	*vp = (fb ? fb : &nnix.screen_target)->viewport;
}

static void nnix_framebuffer(Framebuffer *fb) {
	nnix.draw_target = fb;
}

static Framebuffer *nnix_framebuffer_current(void) {
	return nnix.draw_target;
}

static Texture *framebuffer_color(Framebuffer *fb) {
	if(!fb || fb->outputs[0] == FRAMEBUFFER_ATTACH_NONE) {
		return NULL;
	}

	return fb->attachments[fb->outputs[0]].texture;
}

static IntExtent nnix_framebuffer_get_size(Framebuffer *fb) {
	if(!fb) {
		return (IntExtent) { SCREEN_W, SCREEN_H };
	}

	for(uint i = 0; i < FRAMEBUFFER_MAX_ATTACHMENTS; ++i) {
		FramebufferAttachmentQueryResult a = fb->attachments[i];

		if(a.texture) {
			uint w, h;
			nnix_texture_get_size(a.texture, a.miplevel, &w, &h);
			return (IntExtent) { w, h };
		}
	}

	return (IntExtent) { };
}

static void nnix_framebuffer_clear(Framebuffer *fb, BufferKindFlags flags, const Color *colorval, float depthval) {
	if(!(flags & BUFFER_COLOR)) {
		return;
	}

	if(!fb) {
		fill_pixels(nnix.screen, NNIX_W * NNIX_H, color_to_pixel(colorval));
		return;
	}

	for(uint i = FRAMEBUFFER_ATTACH_COLOR0; i < FRAMEBUFFER_MAX_ATTACHMENTS; ++i) {
		Texture *tex = fb->attachments[i].texture;

		if(tex) {
			nnix_texture_clear(tex, colorval);
		}
	}
}

// 대상 픽셀 버퍼와 크기. 화면이면 NNIX 화면 버퍼다
static PixelRGBA8 *target_pixels(Framebuffer *fb, int *w, int *h) {
	if(!fb) {
		*w = NNIX_W;
		*h = NNIX_H;
		return nnix.screen;
	}

	Texture *tex = framebuffer_color(fb);

	if(!tex || !tex->pixels) {
		return NULL;
	}

	*w = tex->params.width;
	*h = tex->params.height;
	return tex->pixels;
}

static void nnix_framebuffer_copy(Framebuffer *dst, Framebuffer *src, BufferKindFlags flags) {
	if(!(flags & BUFFER_COLOR)) {
		return;
	}

	int dw, dh, sw, sh;
	PixelRGBA8 *d = target_pixels(dst, &dw, &dh);
	PixelRGBA8 *s = target_pixels(src, &sw, &sh);

	if(!d || !s || d == s) {
		return;
	}

	for(int y = 0; y < dh; ++y) {
		const PixelRGBA8 *row = s + (size_t)(y * sh / dh) * sw;
		PixelRGBA8 *out = d + (size_t)y * dw;

		for(int x = 0; x < dw; ++x) {
			out[x] = row[x * sw / dw];
		}
	}
}

/*
 * 그리기 상태
 */

static void nnix_color4(float r, float g, float b, float a) {
	nnix.color = (Color) { { r, g, b, a } };
}

static const Color *nnix_color_current(void) {
	return &nnix.color;
}

static void nnix_blend(BlendMode mode) {
	nnix.blend = mode;
}

static BlendMode nnix_blend_current(void) {
	return nnix.blend;
}

// 셰이더 유니폼은 텍스처("tex")만 받는다
static Uniform *nnix_shader_uniform(ShaderProgram *prog, const char *uniform_name, hash_t uniform_name_hash) {
	return strcmp(uniform_name, "tex") == 0 ? (Uniform*)&nnix.sampler_uniform : NULL;
}

static UniformType nnix_uniform_type(Uniform *uniform) {
	return UNIFORM_SAMPLER_2D;
}

static void nnix_uniform(Uniform *uniform, uint offset, uint count, const void *data) {
	if(uniform == (Uniform*)&nnix.sampler_uniform && offset == 0 && count > 0) {
		nnix.quad_texture = *(Texture *const *)data;
	}
}

/*
 * 스프라이트 그리기: 단위 사각형(-0.5~0.5)을 모델뷰·투영 행렬로 옮기고, 덮는 픽셀마다 텍스처 좌표를 역산한다
 */

typedef struct Point2 {
	float x, y;
} Point2;

static Point2 project_point(const mat4 mv, const mat4 proj, float px, float py, Point2 extent, Point2 offset) {
	vec4 view, clip;

	for(int i = 0; i < 4; ++i) {
		view[i] = mv[0][i] * px + mv[1][i] * py + mv[3][i];
	}

	for(int i = 0; i < 4; ++i) {
		clip[i] = proj[0][i] * view[0] + proj[1][i] * view[1] + proj[2][i] * view[2] + proj[3][i] * view[3];
	}

	if(clip[3] != 0 && clip[3] != 1) {
		clip[0] /= clip[3];
		clip[1] /= clip[3];
	}

	return (Point2) {
		offset.x + (1 + clip[0]) * extent.x * 0.5f,
		offset.y + (1 + clip[1]) * extent.y * 0.5f,
	};
}

static float cross2(Point2 a, Point2 b) {
	return a.x * b.y - a.y * b.x;
}

bool nnix_renderer_active(void) {
	return nnix.active;
}

void nnix_renderer_sprite(Texture *tex, const SpriteInstanceAttribs *sprite, const mat4 projection, BlendMode blend) {
	int width, height;
	PixelRGBA8 *pixels = target_pixels(nnix.draw_target, &width, &height);

	if(!pixels || (tex && (!tex->pixels || tex == framebuffer_color(nnix.draw_target)))) {
		return;
	}

	// 화면 대상의 뷰포트는 게임 화면 단위(SCREEN_W×SCREEN_H)라 NNIX 화면 크기로 줄인다
	const FloatRect *vp = &(nnix.draw_target ? nnix.draw_target : &nnix.screen_target)->viewport;
	float sx = nnix.draw_target ? 1.0f : (float)width / SCREEN_W;
	float sy = nnix.draw_target ? 1.0f : (float)height / SCREEN_H;
	Point2 extent = { vp->w * sx, vp->h * sy };
	Point2 offset = { vp->x * sx, vp->y * sy };

	Point2 o = project_point(sprite->mv_transform, projection, -0.5f, -0.5f, extent, offset);
	Point2 r = project_point(sprite->mv_transform, projection,  0.5f, -0.5f, extent, offset);
	Point2 b = project_point(sprite->mv_transform, projection, -0.5f,  0.5f, extent, offset);
	Point2 u = { r.x - o.x, r.y - o.y };
	Point2 v = { b.x - o.x, b.y - o.y };
	Point2 c = { r.x + v.x, r.y + v.y };
	float area = cross2(u, v);

	if(area == 0) {
		return;
	}

	int x0 = clamp((int)floorf(min(min(o.x, r.x), min(b.x, c.x))), 0, width);
	int y0 = clamp((int)floorf(min(min(o.y, r.y), min(b.y, c.y))), 0, height);
	int x1 = clamp((int)ceilf(max(max(o.x, r.x), max(b.x, c.x))), 0, width);
	int y1 = clamp((int)ceilf(max(max(o.y, r.y), max(b.y, c.y))), 0, height);

	const float *rgba = sprite->rgba.rgba;
	float ds = v.y / area, dt = -u.y / area;
	float tu0 = sprite->texrect.x, tv0 = sprite->texrect.y;
	float tuw = sprite->texrect.w, tvh = sprite->texrect.h;
	int tw = tex ? (int)tex->params.width : 1;
	int th = tex ? (int)tex->params.height : 1;

	for(int y = y0; y < y1; ++y) {
		Point2 d = { x0 + 0.5f - o.x, y + 0.5f - o.y };
		float s = cross2(d, v) / area;
		float t = cross2(u, d) / area;
		PixelRGBA8 *row = pixels + (size_t)y * width;

		for(int x = x0; x < x1; ++x, s += ds, t += dt) {
			if(s < 0 || s >= 1 || t < 0 || t >= 1) {
				continue;
			}

			float src[4] = { rgba[0], rgba[1], rgba[2], rgba[3] };

			if(tex) {
				int px = clamp((int)((tu0 + s * tuw) * tw), 0, tw - 1);
				int py = clamp((int)((tv0 + t * tvh) * th), 0, th - 1);
				PixelRGBA8 p = tex->pixels[(size_t)py * tw + px];
				src[0] *= p.r / 255.0f;
				src[1] *= p.g / 255.0f;
				src[2] *= p.b / 255.0f;
				src[3] *= p.a / 255.0f;
			}

			blend_pixel(blend, src, row + x);
		}
	}
}

// 사각형 모델 그리기(텍스처 하나를 화면·프레임버퍼에 옮겨 그릴 때). 그 밖의 모델은 그리지 않는다
static void nnix_draw(VertexArray *varr, Primitive prim, uint first, uint count, uint instances, uint base_instance) {
	const Model *quad = r_model_get_quad();

	if(varr != quad->vertex_array || prim != quad->primitive || first != quad->offset || count != quad->num_vertices || instances > 1) {
		return;
	}

	SpriteInstanceAttribs sprite = {
		.rgba = nnix.color,
		.texrect = { .x = 0, .y = 0, .w = 1, .h = 1 },
	};
	glm_mat4_copy(*r_mat_mv_current_ptr(), sprite.mv_transform);
	nnix_renderer_sprite(nnix.quad_texture, &sprite, *r_mat_proj_current_ptr(), nnix.blend);
}

/*
 * 프레임: RGB 화면을 4×4 순서 디더링으로 3-3-2 팔레트 번호로 줄여 낸다
 */

static const uint8_t bayer4[4][4] = {
	{  0,  8,  2, 10 },
	{ 12,  4, 14,  6 },
	{  3, 11,  1,  9 },
	{ 15,  7, 13,  5 },
};

static uint quantize(uint value, uint levels, uint threshold) {
	// value 0~255를 levels단계로, 단계 사이는 threshold(0~15)로 디더링
	uint scaled = value * (levels - 1) * 16 / 255;
	uint q = scaled / 16 + ((scaled % 16) > threshold);
	return min(q, levels - 1);
}

static void nnix_begin_frame(void) {
	fill_pixels(nnix.screen, NNIX_W * NNIX_H, (PixelRGBA8) { .a = 255 });
}

static bool nnix_present_frame(void) {
	for(int y = 0; y < NNIX_H; ++y) {
		const PixelRGBA8 *src = nnix.screen + (size_t)y * NNIX_W;
		uint8_t *dst = nnix.indexed_screen + (size_t)y * NNIX_W;

		for(int x = 0; x < NNIX_W; ++x) {
			uint th = bayer4[y & 3][x & 3];
			dst[x] = (quantize(src[x].r, 8, th) << 5) | (quantize(src[x].g, 8, th) << 2) | quantize(src[x].b, 4, th);
		}
	}

	sys_video_indexed_present(nnix.palette);
	return true;
}

static bool nnix_init(RendererBackend *backend, const RendererInitParams *params) {
	_r_backend_inherit(backend, &_r_backend_null);

	void *screen, *mask;

	if(sys_video_indexed_open(&screen, &mask) != 0) {
		log_error("NNIX 8비트 화면을 열 수 없습니다");
		return false;
	}

	nnix.indexed_screen = screen;
	nnix.screen_target.viewport = (FloatRect) { .x = 0, .y = 0, .w = SCREEN_W, .h = SCREEN_H };
	nnix.color = (Color) { { 1, 1, 1, 1 } };
	nnix.blend = BLEND_NONE;

	for(uint i = 0; i < 256; ++i) {
		nnix.palette[3 * i + 0] = ((i >> 5) & 7) * 255 / 7;
		nnix.palette[3 * i + 1] = ((i >> 2) & 7) * 255 / 7;
		nnix.palette[3 * i + 2] = (i & 3) * 255 / 3;
	}

	nnix.active = true;
	return true;
}

static void nnix_shutdown(void) {
	nnix.active = false;
}

RendererBackend _r_backend_nnix = {
	.name = "nnix",
	.funcs = {
		.init = nnix_init,
		.shutdown = nnix_shutdown,
		.draw = nnix_draw,
		.color4 = nnix_color4,
		.color_current = nnix_color_current,
		.blend = nnix_blend,
		.blend_current = nnix_blend_current,
		.shader_uniform = nnix_shader_uniform,
		.uniform_type = nnix_uniform_type,
		.uniform = nnix_uniform,
		.texture_create = nnix_texture_create,
		.texture_destroy = nnix_texture_destroy,
		.texture_get_size = nnix_texture_get_size,
		.texture_get_params = nnix_texture_get_params,
		.texture_fill = nnix_texture_fill,
		.texture_fill_region = nnix_texture_fill_region,
		.texture_type_query = nnix_texture_type_query,
		.texture_transfer = nnix_texture_transfer,
		.texture_clear = nnix_texture_clear,
		.framebuffer_create = nnix_framebuffer_create,
		.framebuffer_destroy = nnix_framebuffer_destroy,
		.framebuffer_attach = nnix_framebuffer_attach,
		.framebuffer_query_attachment = nnix_framebuffer_query_attachment,
		.framebuffer_outputs = nnix_framebuffer_outputs,
		.framebuffer_viewport = nnix_framebuffer_viewport,
		.framebuffer_viewport_current = nnix_framebuffer_viewport_current,
		.framebuffer = nnix_framebuffer,
		.framebuffer_current = nnix_framebuffer_current,
		.framebuffer_get_size = nnix_framebuffer_get_size,
		.framebuffer_clear = nnix_framebuffer_clear,
		.framebuffer_copy = nnix_framebuffer_copy,
		.begin_frame = nnix_begin_frame,
		.present_frame = nnix_present_frame,
	},
};
