#!/usr/bin/env python3

# 리소스의 .basis·.webp·.png 텍스처를 640×480 화면에 맞는 크기로 줄여 다시 저장한다.
#
# - 화면 높이 전체에 그리는 2D 그림(컷신·로딩·메인 메뉴 배경)은 높이를 --screen-height(480)에 맞춰
#   640×480 화면에서 1:1이 되게 한다. 이미 그 높이 이하면 그대로 둔다(여러 번 돌려도 결과가 같다).
# - 그 밖의 텍스처(3D 배경 등)는 원근 때문에 정해진 화면 크기가 없으므로 긴 변을 --max-size 이하로 줄인다.
# - 원본 이미지가 저장소에 없으므로 .basis를 basisu로 풀어 0단계(가장 큰 밉맵)를 줄이고,
#   헤더의 userdata0(채널·sRGB·노멀맵 플래그)과 밉맵 유무를 그대로 살려 다시 압축한다.
# - 2D가 아닌 텍스처(큐브맵 등)와 UASTC 텍스처는 건드리지 않는다.

import argparse
import fnmatch
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

BASISU_TAISEI_ID            = 0x52656900
BASISU_TAISEI_CHANNELS      = ('r', 'rg', 'rgb', 'rgba')
BASISU_TAISEI_CHANNELS_MASK = 0x3
BASISU_TAISEI_SRGB          = 0x4
BASISU_TAISEI_NORMALMAP     = 0x8
BASISU_TAISEI_GRAYALPHA     = 0x10

# 게임 좌표 2배 해상도로 화면에 고정 크기로 그리는 2D 그림(gfx 기준 경로)
SCREEN_2D_PATTERNS = (
    'cutscenes/*',
    'loading.basis',
    'menu/mainmenubg.basis',
)


def read_header(path):
    d = path.read_bytes()
    if d[:2] != b'sB':
        raise ValueError('not a .basis file')

    total_slices = int.from_bytes(d[14:17], 'little')
    total_images = int.from_bytes(d[17:20], 'little')
    tex_format   = d[20]
    tex_type     = d[23]
    userdata0, userdata1 = struct.unpack_from('<II', d, 31)
    slice_desc_ofs = struct.unpack_from('<I', d, 65)[0]

    # 슬라이스 설명: image_index(3) level_index(1) flags(1) orig_width(2) orig_height(2) ... (23바이트)
    levels = 0
    width = height = 0
    for i in range(total_slices):
        ofs = slice_desc_ofs + i * 23
        image_index = int.from_bytes(d[ofs:ofs + 3], 'little')
        level_index = d[ofs + 3]
        if image_index == 0:
            levels = max(levels, level_index + 1)
            if level_index == 0:
                width, height = struct.unpack_from('<HH', d, ofs + 5)

    return dict(
        images=total_images, tex_format=tex_format, tex_type=tex_type,
        userdata0=userdata0, userdata1=userdata1,
        levels=levels, width=width, height=height,
    )


def target_size(rel, w, h, max_size, screen_height):
    if any(fnmatch.fnmatch(rel, p) for p in SCREEN_2D_PATTERNS):
        if h <= screen_height:
            return w, h
        return round(w * screen_height / h), screen_height

    longest = max(w, h)
    if longest <= max_size:
        return w, h

    f = max_size / longest
    return max(1, round(w * f)), max(1, round(h * f))


def unpack_level0(basisu, src, tmp, has_alpha_layout):
    # ETC1S는 ETC2_RGBA(형식 1)로 풀면 색·알파가 그대로 나온다
    subprocess.run(
        [basisu, '-unpack', '-no_ktx', '-format_only', '1', str(src)],
        cwd=tmp, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    # 밉맵이 있으면 파일 이름에 단계 번호(_0)가 붙고, 한 단계뿐이면 붙지 않는다
    kind = 'rgba' if has_alpha_layout else 'rgb'
    for name in (f'{src.stem}_unpacked_{kind}_ETC2_RGBA_0_0000.png', f'{src.stem}_unpacked_{kind}_ETC2_RGBA_0000.png'):
        png = tmp / name
        if png.is_file():
            return png
    raise RuntimeError(f'unpack failed: no level 0 image for {src.name}')


def encode(basisu, png, out, hdr):
    ud0 = hdr['userdata0']
    channels = BASISU_TAISEI_CHANNELS[ud0 & BASISU_TAISEI_CHANNELS_MASK]
    srgb = bool(ud0 & BASISU_TAISEI_SRGB)
    normal = bool(ud0 & BASISU_TAISEI_NORMALMAP)

    cmd = [basisu, '-basis', '-file', str(png), '-output_file', str(out)]

    if normal:
        cmd += ['-normal_map']

    if not srgb:
        cmd += ['-linear']

    if hdr['levels'] > 1:
        cmd += ['-mipmap', '-mip_srgb' if srgb else '-mip_linear']
        if normal:
            cmd += ['-mip_scale', '0.5']

    if channels == 'rg':
        cmd += ['-separate_rg_to_color_alpha']

    if channels not in ('rg', 'rgba'):
        cmd += ['-no_alpha']

    cmd += [
        '-userdata0', str(ud0),
        '-userdata1', str(hdr['userdata1']),
        '-mip_slow', '-comp_level', '2', '-q', '255',
    ]

    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)


def shrink_one(args, path, gfx):
    rel = path.relative_to(gfx).as_posix()
    hdr = read_header(path)
    w, h = hdr['width'], hdr['height']

    if hdr['tex_type'] != 0 or hdr['images'] != 1:
        return f'skip (not 2D)  {rel}'

    if hdr['tex_format'] != 0:
        return f'skip (not ETC1S)  {rel}'

    nw, nh = target_size(rel, w, h, args.max_size, args.screen_height)
    if (nw, nh) == (w, h):
        return f'keep {w}x{h}  {rel}'

    if args.dry_run:
        return f'{w}x{h} -> {nw}x{nh}  {rel}'

    ud0 = hdr['userdata0']
    channels = BASISU_TAISEI_CHANNELS[ud0 & BASISU_TAISEI_CHANNELS_MASK]
    alpha_layout = channels in ('rg', 'rgba')

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        src = tmp / path.name
        shutil.copyfile(path, src)
        png = unpack_level0(args.basisu, src, tmp, alpha_layout)

        with Image.open(png) as img:
            img = img.convert('RGBA' if alpha_layout else 'RGB')

            if channels == 'rg':
                # 저장된 배치는 RGB=R, A=G다. 다시 압축할 입력은 R, G 채널로 되돌린다
                r, _, _, a = img.split()
                img = Image.merge('RGB', (r, a, Image.new('L', img.size, 0)))

            small = img.resize((nw, nh), Image.Resampling.LANCZOS)
            resized = tmp / 'resized.png'
            small.save(resized)

        out = tmp / 'out.basis'
        encode(args.basisu, resized, out, hdr)
        shutil.copyfile(out, path)

    return f'{w}x{h} -> {nw}x{nh}  {rel}'


def shrink_image_file(args, path, gfx):
    # .webp·.png 텍스처는 긴 변만 --max-size 이하로 줄이고 같은 형식(무손실)으로 저장한다
    rel = path.relative_to(gfx).as_posix()

    with Image.open(path) as img:
        w, h = img.size
        nw, nh = target_size(rel, w, h, args.max_size, args.screen_height)

        if (nw, nh) == (w, h):
            return f'keep {w}x{h}  {rel}'

        if args.dry_run:
            return f'{w}x{h} -> {nw}x{nh}  {rel}'

        mode = img.mode
        img.load()

    if mode == 'RGBA':
        small = img.convert('RGBa').resize((nw, nh), Image.Resampling.LANCZOS).convert('RGBA')
    else:
        small = img.resize((nw, nh), Image.Resampling.LANCZOS)

    if path.suffix.lower() == '.webp':
        small.save(path, lossless=True, quality=100, method=6)
    else:
        small.save(path, optimize=True)

    return f'{w}x{h} -> {nw}x{nh}  {rel}'


def main():
    parser = argparse.ArgumentParser(description='Shrink .basis textures to fit a 640x480 screen')
    parser.add_argument('gfx_dir', type=Path, help='resources/00-taisei.pkgdir/gfx')
    parser.add_argument('--basisu', default='basisu', help='Basis Universal encoder command')
    parser.add_argument('--max-size', type=int, default=512, help='longest side for non-screen textures (default: 512)')
    parser.add_argument('--screen-height', type=int, default=480, help='height for screen-sized 2D images (default: 480)')
    parser.add_argument('--dry-run', action='store_true', help='print planned sizes only')
    args = parser.parse_args()

    gfx = args.gfx_dir.resolve()
    failed = 0

    for path in sorted(gfx.glob('**/*.basis')):
        try:
            print(shrink_one(args, path, gfx), flush=True)
        except Exception as e:
            failed += 1
            print(f'FAILED {path.relative_to(gfx).as_posix()}: {e}', flush=True)

    for path in sorted(p for p in gfx.glob('**/*.*') if p.suffix.lower() in ('.webp', '.png')):
        try:
            print(shrink_image_file(args, path, gfx), flush=True)
        except Exception as e:
            failed += 1
            print(f'FAILED {path.relative_to(gfx).as_posix()}: {e}', flush=True)

    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
