/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

#include "shader_object.h"

#include "../common/shaderlib/reflect.h"
#include "../glcommon/debug.h"
#include "../glcommon/shaders.h"

bool gl33_shader_language_supported(const ShaderLangInfo *lang, SPIRVTranspileOptions *transpile_opts) {
	if(glcommon_shader_lang_table.data) {
		dynarray_foreach_elem(&glcommon_shader_lang_table, ShaderLangInfo *l, {
			if(!memcmp(l, lang, sizeof(*l))) {
				return true;
			}
		});

		if(transpile_opts) {
			const ShaderLangInfo *target = &dynarray_get(&glcommon_shader_lang_table, 0);
			transpile_opts->compile.target = SPIRV_TARGET_OPENGL_450;
			transpile_opts->decompile.lang = target;

			// ESSL 3.00·GLSL 3.30 미만은 정점 속성 위치를 셰이더에 쓸 수 없다.
			// 반사 정보로 이름·위치를 받아 링크 전에 묶는다(gl33_shader_program_link)
			GLSLVersion v = target->glsl.version;
			if(target->lang == SHLANG_GLSL && (
				(v.profile == GLSL_PROFILE_ES && v.version < 300) ||
				(v.profile != GLSL_PROFILE_ES && v.version < 330)
			)) {
				transpile_opts->decompile.reflect = true;
			}
		}

		return false;
	}

	// No table. Should never actually happen, but let's just hope it works, right?

	bool supported = lang->lang == SHLANG_GLSL;

	if(!supported && transpile_opts) {
		static const ShaderLangInfo fallback_info = {
			.lang = SHLANG_GLSL,
			.glsl.version = {
				.version = 330,
				GLSL_PROFILE_CORE,
			}
		};
		transpile_opts->compile.target = SPIRV_TARGET_OPENGL_450;
		transpile_opts->decompile.lang = &fallback_info;
	}

	return supported;
}

static void print_info_log(GLuint shader) {
	GLint len = 0, alen = 0;
	glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);

	if(len > 1) {
		char log[len] = {};
		glGetShaderInfoLog(shader, len, &alen, log);

		log_warn(
			"\n== Shader object compilation log (%u) ==\n%s\n== End of shader object compilation log (%u) ==",
				 shader, log, shader
		);
	}
}

ShaderObject *gl33_shader_object_compile(ShaderSource *source) {
	assert(r_shader_language_supported(&source->lang, NULL));

	GLuint gl_handle = glCreateShader(
		source->stage == SHADER_STAGE_VERTEX
			? GL_VERTEX_SHADER
			: GL_FRAGMENT_SHADER
	);

	GLint status;

	// log_debug("Source code for %s:\n%s", path, source->content);

	glShaderSource(
		gl_handle, 1,
		(const GLchar*[]) { source->content },
		(GLint[])         { source->content_size - 1 }
	);

	glCompileShader(gl_handle);

#if defined DEBUG && !defined STATIC_GLES3
	if(GLAD_GL_ANGLE_translated_shader_source) {
		GLint srclen;
		glGetShaderiv(gl_handle, GL_TRANSLATED_SHADER_SOURCE_LENGTH_ANGLE, &srclen);

		if(srclen > 0) {
			char buf[srclen];
			glGetTranslatedShaderSourceANGLE(gl_handle, sizeof(buf), NULL, buf);
			log_debug("Final shader source (as translated by ANGLE):\n%s", buf);
		}
	}
#endif

	glGetShaderiv(gl_handle, GL_COMPILE_STATUS, &status);
	print_info_log(gl_handle);

	ShaderObject *shobj = NULL;

	if(status) {
		shobj = ALLOC(ShaderObject, {
			.gl_handle = gl_handle,
			.stage = source->stage,
		});

		snprintf(shobj->debug_label, sizeof(shobj->debug_label), "Shader object #%i", gl_handle);

		if(source->stage == SHADER_STAGE_VERTEX && source->reflection && source->reflection->num_inputs) {
			const ShaderReflection *r = source->reflection;
			shobj->num_attrib_bindings = r->num_inputs;
			shobj->attrib_bindings = ALLOC_ARRAY(r->num_inputs, GL33AttribBinding);

			for(uint i = 0; i < r->num_inputs; ++i) {
				shobj->attrib_bindings[i] = (GL33AttribBinding) {
					.name = mem_strdup(r->inputs[i].name),
					.location = r->inputs[i].location,
				};
			}
		}
	} else {
		glDeleteShader(gl_handle);
	}

	return shobj;
}

static void free_attrib_bindings(ShaderObject *shobj) {
	for(uint i = 0; i < shobj->num_attrib_bindings; ++i) {
		mem_free(shobj->attrib_bindings[i].name);
	}

	mem_free(shobj->attrib_bindings);
	shobj->attrib_bindings = NULL;
	shobj->num_attrib_bindings = 0;
}

void gl33_shader_object_destroy(ShaderObject *shobj) {
	glDeleteShader(shobj->gl_handle);
	free_attrib_bindings(shobj);
	mem_free(shobj);
}

void gl33_shader_object_set_debug_label(ShaderObject *shobj, const char *label) {
	glcommon_set_debug_label(shobj->debug_label, "Shader object", GL_SHADER, shobj->gl_handle, label);
}

const char *gl33_shader_object_get_debug_label(ShaderObject *shobj) {
	return shobj->debug_label;
}

bool gl33_shader_object_transfer(ShaderObject *dst, ShaderObject *src) {
	if(UNLIKELY(dst->stage != src->stage)) {
		log_error("Shader object changed stage");
		return false;
	}

	glDeleteShader(dst->gl_handle);
	free_attrib_bindings(dst);

	*dst = *src;
	mem_free(src);

	return true;
}
