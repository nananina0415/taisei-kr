/*
 * This software is licensed under the terms of the MIT License.
 * See COPYING for further information.
 * ---
 * Copyright (c) 2011-2026, Lukas Weber <laochailan@web.de>.
 * Copyright (c) 2012-2026, Andrei Alexeyev <akari@taisei-project.org>.
 */

#pragma once
#include "taisei.h"

#include "hirestime.h"

typedef struct {
	hrtime_t frametimes[120]; // size = number of frames to average
	double fps; // average fps over the last X frames
	hrtime_t frametime; // average frame time over the last X frames;
	hrtime_t last_update_time; // internal; last time the average was recalculated
} FPSCounter;

uint32_t get_effective_frameskip(void);

// 화면이 끊겨도 되는 구간(폭탄·피격 등)에서 쓰는 그리기 간격. 0이면 끈다.
// 켜져 있으면 그리기 간격을 이 값 이상으로 늘리고, 늦어진 로직 틱을 한 바퀴에 이 값까지 몰아서 돌린다
#define FRAMESKIP_BOOST_DEFAULT 4
void framerate_set_skip_boost(uint32_t frameskip);
uint32_t framerate_get_skip_boost(void);
void fpscounter_reset(FPSCounter *fps);
void fpscounter_update(FPSCounter *fps, hrtime_t when);
