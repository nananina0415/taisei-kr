/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

/*
 * OpenGL ES 2.0 렌더러. gl33 코드를 ES 2.0 컨텍스트로 쓰고, ES 2.0에 없는 기능만 대신한다.
 * - 셰이더: 런타임 변환기로 ESSL 1.00을 만든다(gl33_shader_language_supported).
 * - 인스턴싱: instancing.c가 흉내 낸다.
 * - 프레임버퍼 복사: glBlitFramebuffer 대신 fbcopy.c가 그린다.
 */

#include "gles20.h"

#include "../gl33/framebuffer.h"
#include "../gl33/gl33.h"
#include "../glcommon/opengl.h"
#include "../glcommon/vtable.h"
#include "../glescommon/gles.h"
#include "fbcopy.h"
#include "instancing.h"
#include "util.h"

#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#include <SDL3/SDL_egl.h>

#ifndef EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE
#define EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE 0x3483
#endif

// ANGLE은 ES 2.0을 요청해도 하위 호환되는 ES 3.x 컨텍스트를 준다. 정말 ES 2.0으로 만들게 한다
static SDL_EGLint *gles20_egl_context_attribs(void *userdata, SDL_EGLDisplay display, SDL_EGLConfig config) {
	typedef const char *(*QueryStringFunc)(SDL_EGLDisplay, SDL_EGLint);
	QueryStringFunc query_string = (QueryStringFunc)SDL_EGL_GetProcAddress("eglQueryString");
	const char *exts = query_string ? query_string(display, EGL_EXTENSIONS) : NULL;

	if(exts && strstr(exts, "EGL_ANGLE_create_context_backwards_compatible")) {
		SDL_EGLint a[] = { EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE, EGL_FALSE, EGL_NONE };
		return memcpy(SDL_malloc(sizeof(a)), a, sizeof(a));
	}

	SDL_EGLint a[] = { EGL_NONE };
	return memcpy(SDL_malloc(sizeof(a)), a, sizeof(a));
}

static bool gles20_init(RendererBackend *backend, const RendererInitParams *params) {
	SDL_EGL_SetAttributeCallbacks(NULL, NULL, gles20_egl_context_attribs, NULL);
	return gles_init(backend, params, 2, 0);
}

static bool gles20_init_context(RendererBackend *backend, SDL_Window *w) {
	if(!gles_init_context(backend, w)) {
		return false;
	}

	if(!glext.vertex_array_object) {
		log_error("OpenGL ES 2.0 context does not support vertex array objects (OES_vertex_array_object)");
		return false;
	}

	gles20_instancing_init();
	gles20_fbcopy_init(backend);
	return true;
}

static void gles20_shutdown(void) {
	gles20_fbcopy_shutdown();
	gles20_instancing_shutdown();
	_r_backend_gl33.funcs.shutdown();
}

// ES 2.0에 없는 텍스처 타입(부동소수점·16비트 등)을 대신할 타입. 앞에서부터 되는 것을 쓴다
static TextureType gles20_texture_type_fallback(TextureType type, TextureFlags flags) {
	static const TextureType depth[] = { TEX_TYPE_DEPTH_24, TEX_TYPE_DEPTH_16, TEX_TYPE_DEPTH_32, TEX_TYPE_DEPTH_8 };
	static const TextureType rgba[] = { TEX_TYPE_RGBA_8 };
	static const TextureType rgb[] = { TEX_TYPE_RGB_8, TEX_TYPE_RGBA_8 };
	static const TextureType rg[] = { TEX_TYPE_RG_8, TEX_TYPE_RGBA_8 };
	static const TextureType r[] = { TEX_TYPE_R_8, TEX_TYPE_RGBA_8 };

	const TextureType *list;
	uint count;

	#define USE(a) (list = (a), count = ARRAY_SIZE(a))

	if(TEX_TYPE_IS_DEPTH(type)) {
		USE(depth);
	} else switch(type) {
		case TEX_TYPE_RGB_16: case TEX_TYPE_RGB_16_FLOAT: case TEX_TYPE_RGB_32_FLOAT: USE(rgb); break;
		case TEX_TYPE_RG_16: case TEX_TYPE_RG_16_FLOAT: case TEX_TYPE_RG_32_FLOAT: USE(rg); break;
		case TEX_TYPE_R_16: case TEX_TYPE_R_16_FLOAT: case TEX_TYPE_R_32_FLOAT: USE(r); break;
		default: USE(rgba); break;
	}

	#undef USE

	for(uint i = 0; i < count; ++i) {
		if(_r_backend_gl33.funcs.texture_type_query(list[i], flags, PIXMAP_FORMAT_RGBA8, NULL)) {
			return list[i];
		}
	}

	return TEX_TYPE_INVALID;
}

// 압축 텍스처는 ETC1만 쓴다. ETC1은 vc4(라즈베리 파이 3)가 하드웨어로 풀어 무압축 RGBA의 1/8 메모리로 올라간다.
// S3TC·ASTC는 Mesa가 흉내 내는 형식이라 부분 올리기(glCompressedTexSubImage2D)가 실패하므로, 로더가 무압축으로 풀어 올린다
static bool gles20_texture_type_query(TextureType type, TextureFlags flags, PixmapFormat pxfmt, TextureTypeQueryResult *result) {
	if(TEX_TYPE_IS_COMPRESSED(type) && type != TEX_TYPE_COMPRESSED_ETC1_RGB) {
		return false;
	}

	return _r_backend_gl33.funcs.texture_type_query(type, flags, pxfmt, result);
}

static Texture *gles20_texture_create(const TextureParams *params) {
	if(TEX_TYPE_IS_COMPRESSED(params->type) ||
		_r_backend_gl33.funcs.texture_type_query(params->type, params->flags, PIXMAP_FORMAT_RGBA8, NULL)
	) {
		return _r_backend_gl33.funcs.texture_create(params);
	}

	TextureParams p = *params;
	p.type = gles20_texture_type_fallback(params->type, params->flags);

	if(p.type == TEX_TYPE_INVALID) {
		log_error("No usable replacement for texture type %s", r_texture_type_name(params->type));
		p.type = params->type;
	} else {
		log_debug("Texture type %s is not supported; using %s",
			r_texture_type_name(params->type), r_texture_type_name(p.type));
	}

	return _r_backend_gl33.funcs.texture_create(&p);
}

// ES 2.0에는 픽셀 버퍼 객체·동기화 객체가 없어 바로 읽는다(색 첨부 0, RGBA·UNSIGNED_BYTE만)
static void gles20_framebuffer_read_async(
	Framebuffer *framebuffer,
	FramebufferAttachment attachment,
	IntRect region,
	void *userdata,
	FramebufferReadAsyncCallback callback
) {
	if(!framebuffer) {
		// gl33처럼 화면 대신 그 내용을 담는 오프스크린 프레임버퍼를 읽는다
		framebuffer = gl33_get_faux_backbuffer();

		if(attachment == FRAMEBUFFER_ATTACH_NONE) {
			attachment = FRAMEBUFFER_ATTACH_COLOR0;
		}
	}

	if(!framebuffer || attachment != FRAMEBUFFER_ATTACH_COLOR0) {
		callback(NULL, userdata);
		return;
	}

	Pixmap pxm = {
		.width = region.w,
		.height = region.h,
		.format = PIXMAP_FORMAT_RGBA8,
	};

	pxm.data.untyped = pixmap_alloc_buffer(pxm.format, pxm.width, pxm.height, &pxm.data_size);

	GLint prev_fbo;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer->gl_fbo);
	glReadPixels(region.x, region.y, region.w, region.h, GL_RGBA, GL_UNSIGNED_BYTE, pxm.data.untyped);
	glBindFramebuffer(GL_FRAMEBUFFER, prev_fbo);

	callback(&pxm, userdata);
	mem_free(pxm.data.untyped);
}

static void gles20_draw(VertexArray *varr, Primitive prim, uint firstvert, uint count, uint instances, uint base_instance) {
	if(instances) {
		gles20_draw_instanced(varr, prim, firstvert, count, instances, base_instance, false);
	} else {
		_r_backend_gl33.funcs.draw(varr, prim, firstvert, count, 0, 0);
	}
}

static void gles20_draw_indexed(VertexArray *varr, Primitive prim, uint firstidx, uint count, uint instances, uint base_instance) {
	if(instances) {
		gles20_draw_instanced(varr, prim, firstidx, count, instances, base_instance, true);
	} else {
		_r_backend_gl33.funcs.draw_indexed(varr, prim, firstidx, count, 0, 0);
	}
}

RendererBackend _r_backend_gles20 = {
	.name = "gles20",
	.funcs = {
		.init = gles20_init,
		.shutdown = gles20_shutdown,
		.draw = gles20_draw,
		.draw_indexed = gles20_draw_indexed,
		.framebuffer_copy = gles20_fbcopy_framebuffer_copy,
		.texture_create = gles20_texture_create,
		.texture_type_query = gles20_texture_type_query,
		.framebuffer_read_async = gles20_framebuffer_read_async,
		.texture_dump = gles_texture_dump,
	},
	.custom = &(GLBackendData) {
		.vtable = {
			.init_context = gles20_init_context,
		}
	},
};
