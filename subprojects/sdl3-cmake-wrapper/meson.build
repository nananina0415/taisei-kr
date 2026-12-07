project('sdl3-cmake-wrapper')

cmake = import('cmake')
sdl3_options = cmake.subproject_options()
sdl3_options.set_install(false)
sdl3_options.add_cmake_defines({
    'SDL_DISABLE_INSTALL': true,
    'SDL_DISABLE_UNINSTALL': true,
    'SDL_RENDER': false,
    'SDL_POWER': false,
    'SDL_HAPTIC': false,
    'SDL_SENSOR': false,
    'SDL_EXAMPLES': false,
    'SDL_TESTS': false,
    'SDL_SHARED': false,
    'SDL_STATIC': true,
})

passthrough_toggles = [
    'alsa',
    'pipewire',
    'pthreads',
    'pulseaudio',
    'system_iconv',
    'wayland',
    'x11',
]

foreach toggle : passthrough_toggles
    opt = get_option(toggle)

    if not opt.auto()
        sdl3_options.add_cmake_defines({ 'SDL_@0@'.format(toggle.to_upper()) : opt.enabled() })
    endif
endforeach

if host_machine.system() == 'emscripten'
    sdl3_options.add_cmake_defines({ 'EMSCRIPTEN' : true })
endif

if meson.get_external_property('nnix_pi_dir', '') != ''
    # 파이의 HDMI 오디오는 ALSA로 연다. 조이스틱은 NNIX 런타임을 통해 읽는다.
    pi_kmsdrm = meson.get_external_property('nnix_pi_kmsdrm', false)
    sdl3_options.add_cmake_defines({
        'SDL_UNIX_CONSOLE_BUILD' : true,
        'SDL_AUDIO' : true,
        'SDL_ALSA' : true,
        'SDL_PIPEWIRE' : false,
        'SDL_PULSEAUDIO' : false,
        'SDL_JACK' : false,
        'SDL_OSS' : false,
        'SDL_SNDIO' : false,
        'SDL_DISKAUDIO' : false,
        'SDL_DUMMYAUDIO' : false,
        'SDL_DUMMYVIDEO' : true,
        'SDL_OFFSCREEN' : false,
        'SDL_OPENGL' : false,
        'SDL_OPENGLES' : pi_kmsdrm,
        'SDL_GPU' : false,
        'SDL_VULKAN' : false,
        'SDL_X11' : false,
        'SDL_WAYLAND' : false,
        'SDL_KMSDRM' : pi_kmsdrm,
        'SDL_RPI' : false,
        'SDL_ROCKCHIP' : false,
        'SDL_CAMERA' : false,
        'SDL_HIDAPI' : false,
        'SDL_JOYSTICK' : false,
        'SDL_TEST_LIBRARY' : false,
    })
endif

sdl3_subproject = cmake.subproject('sdl3', options : sdl3_options)
sdl3_dep = sdl3_subproject.dependency('SDL3-static')
