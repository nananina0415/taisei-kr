#version 330 core

#include "lib/sprite_main.frag.glslh"
#include "lib/render_context.glslh"
#include "lib/util.glslh"

#ifdef BACKEND_GLES20
// GLES 2.0에는 비트 변환이 없어, 정규화된 float의 부호·지수·가수를 산술로 풀어 같은 16비트 두 개를 만든다
vec2 extract_vec2(float x) {
	float a = abs(customParams.z);

	if(a == 0.0) {
		return vec2(0.0);
	}

	float e = floor(log2(a));
	float m = a / exp2(e);

	// log2의 반올림 오차로 지수가 하나 어긋나면 고친다
	if(m >= 2.0) {
		e += 1.0;
		m *= 0.5;
	} else if(m < 1.0) {
		e -= 1.0;
		m *= 2.0;
	}

	float frac_bits = (m - 1.0) * 128.0;  // 가수 상위 7비트 + 나머지
	float hi = (customParams.z < 0.0 ? 32768.0 : 0.0) + (e + 127.0) * 128.0 + floor(frac_bits);
	float lo = floor(fract(frac_bits) * 65536.0);
	return vec2(lo, hi) / 65535.0;
}
#else
vec2 extract_vec2(float x) {
	uint bits = floatBitsToUint(customParams.z);
	// NOTE: could use unpackUnorm2x16 in GLSL 410
	return vec2(bits & 0xFFFFu, bits >> 16) / float((1 << 16) - 1);
}
#endif

void spriteMain(out vec4 fragColor) {
	vec4 fairy = color * texture(tex, texCoord);
	float p_cloak = customParams.y;

	if(p_cloak == 0) {
		fragColor = fairy;
		return;
	}

	float p_summon = customParams.x;
	vec2 noise_ofs = extract_vec2(customParams.z);
	float globaltime = customParams.w;

	vec2 base_noise_coord = gl_FragCoord.xy / r_viewport.zw;

	vec2 clknoise_coord = vec2(1, 20) * base_noise_coord + noise_ofs + vec2(globaltime);
	float clk = fairy.a * texture(tex_aux0, clknoise_coord).r;
	vec3 n = vec3(0.5, 0.7, 1.0) * clk;
	fairy.rgb = mix(fairy.rgb, lum(fairy.rgb) * n, p_cloak);

	vec2 maskcoord = 4 * base_noise_coord + noise_ofs;
	float mask = texture(tex_aux0, maskcoord).r;
	float m1 = 1 - smoothstep(p_summon, p_summon + 0.2, mask);
	float m2 = 1 - smoothstep(p_summon, p_summon + 0.1, mask);

	vec4 h = 20 * mix(vec4(0, 0, 1, 0), vec4(1, 0.25, 0, 0), m2);
	fragColor = mix(fairy * m1, fairy.a * h, m1 - m2);
}
