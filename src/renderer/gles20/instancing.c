/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

#include "instancing.h"

#include "../gl33/gl33.h"
#include "../gl33/index_buffer.h"
#include "../gl33/shader_program.h"
#include "../gl33/vertex_array.h"
#include "../gl33/vertex_buffer.h"
#include "util.h"

static struct {
	GLuint vbo;
	// 복제한 정점 데이터(float)와 인스턴스 속성 uniform 데이터(vec4)
	float *vertices;
	size_t vertices_capacity;
	float instance_data[GLES20_INSTANCE_BATCH * GLES20_INSTANCE_SLOTS * 4];
	bool warned_prim;
	bool warned_program;
} inst;

void gles20_instancing_init(void) {
	glGenBuffers(1, &inst.vbo);
}

void gles20_instancing_shutdown(void) {
	glDeleteBuffers(1, &inst.vbo);
	mem_free(inst.vertices);
	inst = (typeof(inst)) {};
}

// 버퍼 CPU 사본에서 속성 하나를 읽어 vec4로 바꾼다(빠진 성분은 0, 0, 0, 1)
static void read_attrib(const VertexAttribFormat *a, const uint8_t *src, float out[4]) {
	out[0] = out[1] = out[2] = 0;
	out[3] = 1;
	bool norm = a->spec.conversion == VA_CONVERT_FLOAT_NORMALIZED;

	for(uint e = 0; e < a->spec.elements && e < 4; ++e) {
		switch(a->spec.type) {
			case VA_FLOAT: {
				float v;
				memcpy(&v, src + e * sizeof(v), sizeof(v));
				out[e] = v;
				break;
			}

			case VA_UBYTE:  out[e] = norm ? src[e] / 255.0f : src[e]; break;
			case VA_BYTE:   out[e] = norm ? max(((int8_t*)src)[e] / 127.0f, -1.0f) : ((int8_t*)src)[e]; break;

			case VA_USHORT: {
				uint16_t v;
				memcpy(&v, src + e * sizeof(v), sizeof(v));
				out[e] = norm ? v / 65535.0f : v;
				break;
			}

			case VA_SHORT: {
				int16_t v;
				memcpy(&v, src + e * sizeof(v), sizeof(v));
				out[e] = norm ? max(v / 32767.0f, -1.0f) : v;
				break;
			}

			case VA_UINT: {
				uint32_t v;
				memcpy(&v, src + e * sizeof(v), sizeof(v));
				out[e] = norm ? v / 4294967295.0f : v;
				break;
			}

			case VA_INT: {
				int32_t v;
				memcpy(&v, src + e * sizeof(v), sizeof(v));
				out[e] = norm ? max(v / 2147483647.0f, -1.0f) : v;
				break;
			}

			default: UNREACHABLE;
		}
	}
}

static const uint8_t *attrib_source(VertexArray *varr, const VertexAttribFormat *a, size_t element) {
	VertexBuffer *vbuf = varr->attachments[a->attachment];
	return (const uint8_t*)vbuf->cbuf.cachedbuf.cache + a->offset + a->stride * element;
}

static uint32_t read_index(IndexBuffer *ibuf, size_t i) {
	const uint8_t *data = ibuf->cbuf.cachedbuf.cache;

	switch(ibuf->index_size) {
		case 2: { uint16_t v; memcpy(&v, data + i * 2, 2); return v; }
		case 4: { uint32_t v; memcpy(&v, data + i * 4, 4); return v; }
		default: UNREACHABLE;
	}
}

void gles20_draw_instanced(
	VertexArray *varr, Primitive prim, uint first, uint count, uint instances, uint base_instance, bool indexed
) {
	assert(count > 0);

	// 인스턴스 하나의 정점 순서(삼각형 목록)
	uint num_prim_verts;

	switch(prim) {
		case PRIM_TRIANGLES:
			num_prim_verts = count;
			break;

		case PRIM_TRIANGLE_STRIP:
			num_prim_verts = count >= 3 ? (count - 2) * 3 : 0;
			break;

		default:
			if(!inst.warned_prim) {
				log_warn("Instanced drawing of primitive %i is not supported", prim);
				inst.warned_prim = true;
			}
			return;
	}

	if(num_prim_verts == 0) {
		return;
	}

	uint32_t base_verts[count];

	for(uint i = 0; i < count; ++i) {
		base_verts[i] = indexed ? read_index(NOT_NULL(varr->index_attachment), first + i) : first + i;
	}

	uint32_t prim_verts[num_prim_verts];

	if(prim == PRIM_TRIANGLES) {
		memcpy(prim_verts, base_verts, sizeof(*prim_verts) * count);
	} else {
		for(uint k = 0; k + 2 < count; ++k) {
			// 띠의 홀수 번째 삼각형은 감기 방향을 맞추려고 앞 두 정점을 바꾼다
			prim_verts[k * 3 + 0] = base_verts[k + (k & 1)];
			prim_verts[k * 3 + 1] = base_verts[k + 1 - (k & 1)];
			prim_verts[k * 3 + 2] = base_verts[k + 2];
		}
	}

	void *state;
	gl33_begin_draw(varr, &state);

	ShaderProgram *prog = r_shader_current();

	if(!prog || prog->instancing_attribs_loc < 0) {
		if(!inst.warned_program) {
			log_warn("Shader program %s does not support emulated instancing", prog ? prog->debug_label : "(null)");
			inst.warned_program = true;
		}

		gl33_end_draw(state);
		return;
	}

	// 기본 도형(divisor 0) 속성: 정점마다 vec4씩, 마지막에 인스턴스 번호 float 하나
	uint base_attribs[varr->num_attributes];
	uint num_base_attribs = 0;

	for(uint i = 0; i < varr->num_attributes; ++i) {
		if(varr->attribute_layout[i].spec.divisor == 0 && varr->attachments[varr->attribute_layout[i].attachment]) {
			assert(i != GLES20_INSTANCE_INDEX_LOCATION);
			base_attribs[num_base_attribs++] = i;
		}
	}

	uint vertex_floats = num_base_attribs * 4 + 1;
	size_t batch_verts = (size_t)num_prim_verts * GLES20_INSTANCE_BATCH;
	size_t need = batch_verts * vertex_floats;

	if(inst.vertices_capacity < need) {
		inst.vertices = mem_realloc(inst.vertices, need * sizeof(float));
		inst.vertices_capacity = need;
	}

	// 모든 묶음이 같은 도형을 쓰므로 한 번만 만들어 올린다
	float *out = inst.vertices;

	for(uint b = 0; b < GLES20_INSTANCE_BATCH; ++b) {
		for(uint v = 0; v < num_prim_verts; ++v) {
			for(uint a = 0; a < num_base_attribs; ++a) {
				const VertexAttribFormat *fmt = varr->attribute_layout + base_attribs[a];
				read_attrib(fmt, attrib_source(varr, fmt, prim_verts[v]), out);
				out += 4;
			}

			*out++ = b;
		}
	}

	GLuint vbo_saved = gl33_buffer_current(GL33_BUFFER_BINDING_ARRAY);
	gl33_bind_buffer(GL33_BUFFER_BINDING_ARRAY, inst.vbo);
	gl33_sync_buffer(GL33_BUFFER_BINDING_ARRAY);
	glBufferData(GL_ARRAY_BUFFER, need * sizeof(float), inst.vertices, GL_STREAM_DRAW);

	GLsizei stride = vertex_floats * sizeof(float);

	const uint max_attribs = gl33_max_vertex_attribs();

	for(uint i = 0; i < varr->num_attributes && i < max_attribs; ++i) {
		glDisableVertexAttribArray(i);
	}

	// 인스턴싱 확장이 있는 GL(데스크톱 ANGLE 등)에서는 이 정점 배열에 남은 divisor가 걸리지 않게 0으로 둔다
	bool have_divisor = HAVE_GL_FUNC(glVertexAttribDivisor);

	for(uint a = 0; a < num_base_attribs; ++a) {
		glEnableVertexAttribArray(base_attribs[a]);
		glVertexAttribPointer(base_attribs[a], 4, GL_FLOAT, GL_FALSE, stride, (void*)(a * 4 * sizeof(float)));

		if(have_divisor) {
			glVertexAttribDivisor(base_attribs[a], 0);
		}
	}

	if(have_divisor) {
		glVertexAttribDivisor(GLES20_INSTANCE_INDEX_LOCATION, 0);
	}

	glEnableVertexAttribArray(GLES20_INSTANCE_INDEX_LOCATION);
	glVertexAttribPointer(
		GLES20_INSTANCE_INDEX_LOCATION, 1, GL_FLOAT, GL_FALSE, stride, (void*)(num_base_attribs * 4 * sizeof(float))
	);

	// 인스턴스 속성을 묶음마다 uniform으로 올리고 그린다
	for(uint start = 0; start < instances; start += GLES20_INSTANCE_BATCH) {
		uint n = min(instances - start, (uint)GLES20_INSTANCE_BATCH);
		memset(inst.instance_data, 0, sizeof(float) * n * GLES20_INSTANCE_SLOTS * 4);

		for(uint i = 0; i < varr->num_attributes; ++i) {
			const VertexAttribFormat *fmt = varr->attribute_layout + i;

			if(fmt->spec.divisor == 0 || i >= GLES20_INSTANCE_SLOTS || !varr->attachments[fmt->attachment]) {
				continue;
			}

			for(uint k = 0; k < n; ++k) {
				size_t element = (base_instance + start + k) / fmt->spec.divisor;
				read_attrib(fmt, attrib_source(varr, fmt, element),
					inst.instance_data + (k * GLES20_INSTANCE_SLOTS + i) * 4);
			}
		}

		glUniform4fv(prog->instancing_attribs_loc, n * GLES20_INSTANCE_SLOTS, inst.instance_data);

		if(prog->instancing_base_loc >= 0) {
			glUniform1i(prog->instancing_base_loc, base_instance + start);
		}

		glDrawArrays(GL_TRIANGLES, 0, n * num_prim_verts);
	}

	// 정점 배열 설정을 원래 배치로 되돌리게 한다
	glDisableVertexAttribArray(GLES20_INSTANCE_INDEX_LOCATION);
	varr->layout_dirty_bits |= (1u << varr->num_attributes) - 1;
	varr->prev_num_attributes = max(varr->prev_num_attributes, (uint)GLES20_INSTANCE_INDEX_LOCATION + 1);

	gl33_bind_buffer(GL33_BUFFER_BINDING_ARRAY, vbo_saved);
	gl33_end_draw(state);
}
