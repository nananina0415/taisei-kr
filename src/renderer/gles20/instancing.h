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

/*
 * OpenGL ES 2.0에는 인스턴싱이 없어 흉내 낸다.
 * 인스턴스 속성(divisor > 0)은 위치별로 uniform 배열 r_instanceAttribs에 넣고,
 * 기본 도형을 묶음 크기만큼 복제해 정점마다 묶음 안의 인스턴스 번호(r_instanceIndex)를 붙여 그린다.
 * 값은 resources/00-taisei.pkgdir/shader/lib/instancing_gles20.glslh와 같아야 한다.
 */

// 인스턴스 하나에 주는 위치(location) 칸 수
#define GLES20_INSTANCE_SLOTS 16
// 한 번에 그리는 인스턴스 수
#define GLES20_INSTANCE_BATCH 24
// 인스턴스 번호 정점 속성의 위치
#define GLES20_INSTANCE_INDEX_LOCATION 7

void gles20_instancing_init(void);
void gles20_instancing_shutdown(void);

// 인스턴스 그리기. indexed면 firstvert·count는 색인 버퍼 기준이다
void gles20_draw_instanced(
	VertexArray *varr, Primitive prim, uint first, uint count, uint instances, uint base_instance, bool indexed
);
