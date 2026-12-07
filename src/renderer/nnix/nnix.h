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

// NNIX 소프트웨어 렌더러. 스프라이트 배치는 정점 버퍼 대신 스프라이트를 바로 이쪽에 넘긴다
bool nnix_renderer_active(void);
void nnix_renderer_sprite(Texture *tex, const SpriteInstanceAttribs *sprite, const mat4 projection, BlendMode blend);
