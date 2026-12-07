/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

#include "fbcopy.h"

#include "../common/shaderlib/reflect.h"
#include "hashtable.h"
#include "util.h"

static ShaderProgram *copy_shader;

static struct {
	Uniform *input_color;
	Uniform *target_size;
	Uniform *flip_height;
} copy_uniforms;

static bool warned_depth;

void gles20_fbcopy_init(RendererBackend *backend) {
	static const char frag_src_str[] =
		"#version 100\n"
		"precision mediump float;\n"
		"uniform sampler2D input_color;\n"
		"uniform vec2 target_size;\n"
		"uniform float flip_height;\n"
		"void main(void) {\n"
		"	vec2 fc = gl_FragCoord.xy;\n"
		"	if(flip_height > 0.0) fc.y = flip_height - fc.y;\n"
		"	gl_FragColor = texture2D(input_color, fc / target_size);\n"
		"}\n";

	// 사각형 모델(꼭짓점 ±0.5)을 화면 전체로 늘린다
	static const char vert_src_str[] =
		"#version 100\n"
		"attribute vec3 position;\n"
		"void main(void) {\n"
		"	gl_Position = vec4(position.xy * 2.0, 0.0, 1.0);\n"
		"}\n";

	// ESSL 1.00은 정점 속성 위치를 셰이더에 쓸 수 없어 반사 정보로 넘긴다(사각형 모델의 위치 속성은 0번)
	static ShaderInput vert_inputs[] = {
		{ .name = "position", .location = 0, .num_locations_consumed = 1 },
	};

	static ShaderReflection vert_reflection = {
		.inputs = vert_inputs,
		.num_inputs = ARRAY_SIZE(vert_inputs),
	};

	ShaderSource frag_src = {
		.content = (char*)frag_src_str,
		.content_size = sizeof(frag_src_str),
		.lang.lang = SHLANG_GLSL,
		.lang.glsl.version = { 100, GLSL_PROFILE_ES },
		.stage = SHADER_STAGE_FRAGMENT,
	};

	ShaderSource vert_src = {
		.content = (char*)vert_src_str,
		.content_size = sizeof(vert_src_str),
		.lang.lang = SHLANG_GLSL,
		.lang.glsl.version = { 100, GLSL_PROFILE_ES },
		.stage = SHADER_STAGE_VERTEX,
		.reflection = &vert_reflection,
	};

	ShaderObject *frag_shobj = backend->funcs.shader_object_compile(&frag_src);
	ShaderObject *vert_shobj = backend->funcs.shader_object_compile(&vert_src);

	if(!frag_shobj || !vert_shobj) {
		log_fatal("Failed to compile internal framebuffer copy shader");
	}

	copy_shader = backend->funcs.shader_program_link(2, (ShaderObject*[]) { vert_shobj, frag_shobj });

	if(!copy_shader) {
		log_fatal("Failed to link internal framebuffer copy shader");
	}

	backend->funcs.shader_object_destroy(vert_shobj);
	backend->funcs.shader_object_destroy(frag_shobj);

	#define UNIFORM(u) NOT_NULL(backend->funcs.shader_uniform(copy_shader, u, htutil_hashfunc_string(u)))
	copy_uniforms.input_color = UNIFORM("input_color");
	copy_uniforms.target_size = UNIFORM("target_size");
	copy_uniforms.flip_height = UNIFORM("flip_height");
	#undef UNIFORM
}

void gles20_fbcopy_shutdown(void) {
	r_shader_program_destroy(copy_shader);
	copy_shader = NULL;
}

void gles20_fbcopy_framebuffer_copy(Framebuffer *dst, Framebuffer *src, BufferKindFlags flags) {
	if((flags & BUFFER_DEPTH) && !warned_depth) {
		log_warn("Copying depth buffers is not supported on OpenGL ES 2.0");
		warned_depth = true;
	}

	if(!(flags & BUFFER_COLOR)) {
		return;
	}

	Texture *input = r_framebuffer_get_attachment(src, FRAMEBUFFER_ATTACH_COLOR0);

	if(!input || (dst && !r_framebuffer_get_attachment(dst, FRAMEBUFFER_ATTACH_COLOR0))) {
		return;
	}

	FloatRect viewport_saved;
	r_framebuffer_viewport_current(dst, &viewport_saved);
	IntExtent fbsize = r_framebuffer_get_size(dst);
	r_framebuffer_viewport(dst, 0, 0, fbsize.w, fbsize.h);
	r_state_push();

	r_blend(BLEND_NONE);
	r_scissor(0, 0, fbsize.w, fbsize.h);
	r_disable(RCAP_CULL_FACE);
	r_disable(RCAP_DEPTH_TEST);

	r_framebuffer(dst);
	r_shader_ptr(copy_shader);
	r_uniform_sampler(copy_uniforms.input_color, input);
	r_uniform_vec2(copy_uniforms.target_size, fbsize.w, fbsize.h);
	// 기본 프레임버퍼는 위아래가 뒤집혀 있다
	r_uniform_float(copy_uniforms.flip_height, dst ? 0 : fbsize.h);
	r_draw_quad();

	r_state_pop();
	r_framebuffer_viewport_rect(dst, viewport_saved);
}
