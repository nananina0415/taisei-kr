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
#include "../common/backend.h"

// OpenGL ES 2.0에는 glBlitFramebuffer가 없어, 원본 색 텍스처를 대상 전체에 그려 복사한다(색 첨부 0만)
void gles20_fbcopy_init(RendererBackend *backend);
void gles20_fbcopy_shutdown(void);
void gles20_fbcopy_framebuffer_copy(Framebuffer *dst, Framebuffer *src, BufferKindFlags flags);
