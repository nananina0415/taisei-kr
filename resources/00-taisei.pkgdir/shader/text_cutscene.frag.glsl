#version 330 core

#include "lib/sprite_main.frag.glslh"

float sampleNoise(vec2 tc) {
#ifndef R_NO_DERIVATIVES
	// 미분 함수가 없으면 가로세로 비를 맞추지 않고 그대로 읽는다(노이즈 무늬가 글 상자 비율만큼 늘어난다)
	tc.y *= fwidth(tc.x) / fwidth(tc.y);
#endif
	return texture(tex_aux0, tc).r;
}

void spriteMain(out vec4 fragColor) {
    float mask = sampleNoise(texCoordOverlay);
	float o = customParams.r;
	float xpos = 0.5 + texCoordOverlay.x;
	float slide_factor = 8;
	mask = 1.0 - smoothstep(slide_factor * o * o * 0.95, slide_factor * o, mask + (slide_factor - 1.0) * xpos);
	mask = smoothstep(0.2, 0.8, mask);

	vec3 outlines = texture(tex, texCoord).rgb;

	vec4 highlight = color;
	vec4 fill      = vec4(color.rgb * 0.9, color.a) * mask;
	vec4 border    = vec4(color.rgb * 0.3, color.a) * mask * mask;

	fragColor = outlines.g * mix(border, mix(fill, highlight, outlines.b), outlines.r);
	fragColor.rgb *= mask * mask;
	fragColor *= mask;
}
