/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

#pragma once
#include "taisei.h"

#include "../api.h"
#include "../common/shaderlib/shaderlib.h"
#include "opengl.h"
#include "resource/shader_object.h"

// 정점 속성 위치를 셰이더 안에 쓸 수 없는 GLSL(ESSL 1.00 등)에서, 링크 전에 이름으로 묶을 위치
typedef struct GL33AttribBinding {
	char *name;
	uint location;
} GL33AttribBinding;

struct ShaderObject {
	GLuint gl_handle;
	ShaderStage stage;
	GL33AttribBinding *attrib_bindings;
	uint num_attrib_bindings;
	char debug_label[R_DEBUG_LABEL_SIZE];
};

bool gl33_shader_language_supported(const ShaderLangInfo *lang, SPIRVTranspileOptions *transpile_opts);

ShaderObject *gl33_shader_object_compile(ShaderSource *source);
void gl33_shader_object_destroy(ShaderObject *shobj);
void gl33_shader_object_set_debug_label(ShaderObject *shobj, const char *label);
const char *gl33_shader_object_get_debug_label(ShaderObject *shobj);
bool gl33_shader_object_transfer(ShaderObject *dst, ShaderObject *src);
