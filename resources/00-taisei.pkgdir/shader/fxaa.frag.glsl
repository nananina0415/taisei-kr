#version 330 core

#include "lib/fxaa.glslh"
#include "interface/fxaa.glslh"

void main(void) {
    fragColor = vec4(fxaa(
		tex,
		v_rcpFrame,
		v_coordNW,
		v_coordNE,
		v_coordSW,
		v_coordSE,
		v_coordM
	), 1);
#ifndef BACKEND_GLES20
    // OpenGL ES 2.0은 확장(GL_EXT_frag_depth) 없이 깊이를 쓸 수 없다. FXAA 뒤에는 깊이를 읽는 단계가 없다
    gl_FragDepth = texture(depth, v_coordM).r;
#endif
}
