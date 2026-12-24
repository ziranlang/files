"""Check prepared pictures: upright, bounded, flat and without metadata.

Run: python3 modules/files/tests/photos.py [--web | --android SERIAL]. Needs Pillow. No
window opens. Android runs the provider's class in a shell process and installs nothing.
"""
import argparse
import hashlib
import os
import resource
import subprocess
import tempfile
from pathlib import Path

from PIL import Image

here = Path(__file__).resolve().parent


def flags(*what):
    return subprocess.check_output(
        ['pkg-config', *what, 'gio-unix-2.0', 'gdk-pixbuf-2.0'], text=True).split()


def linux(folder, root, sources):
    program = folder / 'photos'
    subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', *flags('--cflags'),
                    here / 'photos.c', here.parent / 'photos-gtk.c', '-o', program,
                    *flags('--libs')], check=True)
    lines = subprocess.run([program, root, *sources], check=True, text=True,
                           stdout=subprocess.PIPE).stdout.splitlines()
    peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss // 1024
    return lines, f'{peak} MB'


def android(serial, folder, root, sources):
    sdk = Path(os.environ.get('ANDROID_HOME', Path.home() / 'Android/Sdk'))
    platform = max((sdk / 'platforms').glob('android-[0-9][0-9]')) / 'android.jar'
    tools = max((sdk / 'build-tools').iterdir())
    sdk_root = here.parents[2]
    ndk = Path(os.environ.get('ANDROID_NDK_HOME') or max((sdk / 'ndk').iterdir()))
    abi = subprocess.check_output(['adb', '-s', serial, 'shell', 'getprop', 'ro.product.cpu.abi'], text=True).strip()
    triple = {'armeabi-v7a': 'armv7a-linux-androideabi', 'arm64-v8a': 'aarch64-linux-android'}[abi]
    heif = Path(subprocess.check_output(['sh', 'android/heif.sh', abi, ndk], cwd=sdk_root, text=True).strip())
    native = folder / 'libphotos.so'
    compiler = ndk / 'toolchains/llvm/prebuilt/linux-x86_64/bin' / (triple + '21-clang')
    subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O2', '-shared',
                    '-fPIC', '-Wl,-z,defs', '-I', heif / 'include', here.parent / 'photos-android.c',
                    '-L', heif / 'lib', '-lziran_heif', '-ljnigraphics', '-o', native], check=True)
    classes = folder / 'classes'
    subprocess.run(['javac', '-nowarn', '-source', '11', '-target', '11', '-cp', platform,
                    '-d', classes, here / 'PhotosCheck.java', here.parent / 'Photos.java'],
                   check=True, stderr=subprocess.DEVNULL)
    subprocess.run([tools / 'd8', '--min-api', '21', '--lib', platform, '--output', folder,
                    *classes.rglob('*.class')], check=True)
    adb = ['adb', '-s', serial]
    there = '/data/local/tmp/' + folder.name
    subprocess.run([*adb, 'shell', f'mkdir {there} && mkdir {there}/root'], check=True)
    try:
        subprocess.run([*adb, 'push', folder / 'classes.dex', native, heif / 'lib/libziran_heif.so',
                        *(path for path in sources if path.exists()), there],
                       check=True, stdout=subprocess.DEVNULL)
        command = (f'CLASSPATH={there}/classes.dex app_process / '
                   f'com.ziran.modules.PhotosCheck {there}/root '
                   + ' '.join(f'{there}/{path.name}' for path in sources))
        lines = subprocess.run([*adb, 'shell', command], check=True, text=True,
                               stdout=subprocess.PIPE).stdout.splitlines()
        subprocess.run([*adb, 'pull', f'{there}/root/.', root], check=True,
                       stdout=subprocess.DEVNULL)
    finally:
        subprocess.run([*adb, 'shell', f'rm -rf {there}'], check=True)
    note = ', '.join(line for line in lines if line.startswith(('time', 'memory')))
    return [line for line in lines if not line.startswith(('time', 'memory'))], note


def web(root, sources):
    subprocess.run(['node', here / 'camera-web.mjs'], check=True)
    lines = subprocess.run(['node', here / 'photos-web.mjs', root,
                            *(path for path in sources if path.exists())], check=True,
                           text=True, stdout=subprocess.PIPE).stdout.splitlines()
    return [*lines, 'error io'], 'web'


def corner(image):
    """Blue with a red top left corner, so that a turn shows."""
    image.paste((255, 0, 0), (0, 0, image.width // 4, image.height // 4))
    return image


def samples(folder):
    # Taken with the phone on its side: 6 means "turn right to see it upright".
    exif = Image.Exif()
    exif[0x0112] = 6
    exif[0x010f] = 'Secret camera'
    exif.get_ifd(0x8825)[1] = 'S'
    exif.get_ifd(0x8825)[2] = (25.0, 17.0, 0.0)
    blue = (0, 0, 255)
    corner(Image.new('RGB', (4000, 3000), blue)).save(folder / 'turned.jpg', exif=exif)
    clear = Image.new('RGBA', (300, 200), (0, 0, 0, 0))
    clear.paste((0, 128, 0, 255), (0, 0, 100, 200))
    clear.save(folder / 'clear.png')
    corner(Image.new('RGB', (16000, 900), blue)).save(folder / 'wide.jpg')
    corner(Image.new('RGB', (8160, 6120), blue)).save(folder / 'large.jpg')
    # What arrived of a cut off photo is still shown, except by browsers.
    (folder / 'cut.jpg').write_bytes((folder / 'turned.jpg').read_bytes()[:20000])
    (folder / 'text.jpg').write_text('not a picture' * 100)
    (folder / 'empty.png').write_bytes(b'')
    names = ['turned.jpg', 'clear.png', 'wide.jpg', 'large.jpg', 'cut.jpg', 'text.jpg',
             'empty.png']
    # The other seven ways to hold a camera.
    for turn in (2, 3, 4, 5, 7, 8):
        exif = Image.Exif()
        exif[0x0112] = turn
        names.append(f'turn{turn}.jpg')
        corner(Image.new('RGB', (800, 600), blue)).save(folder / names[-1], exif=exif)
    return [folder / name for name in [*names, 'missing.png']]


def check(lines, root, cut):
    size = [line.split() for line in lines]
    expected = [(1920, 2560, 384, 512), (300, 200, 300, 200), (2560, 144, 512, 29),
                (2560, 1920, 512, 384)] + [(1920, 2560, 384, 512)] * cut
    for i, wanted in enumerate(expected):
        found = size[i]
        assert tuple(map(int, found[1:3] + found[5:7])) == wanted, (i, lines)
    assert lines[5:7] == ['error format'] * 2 and lines[-1] == 'error io', lines
    assert cut or lines[4] == 'error format', lines
    names = {name for found in size if len(found) == 8 for name in found[::4]}
    assert names == {path.name for path in root.iterdir()}, lines
    for path in root.iterdir():
        assert path.name == hashlib.sha256(path.read_bytes()).hexdigest() + '.jpg', path
        picture = Image.open(path)
        assert picture.format == 'JPEG' and picture.mode == 'RGB', path
        assert not picture.getexif() and b'Secret' not in path.read_bytes(), path

    def red(name):
        """Which corner is red: (right, bottom)."""
        picture = Image.open(root / name)
        w, h = picture.size
        found = [(x, y) for x in (0, 1) for y in (0, 1)
                 if picture.getpixel((20 + x * (w - 40), 20 + y * (h - 40)))[0] > 200]
        assert len(found) == 1, (name, found)
        return found[0]

    assert red(size[0][0]) == red(size[0][4]) == (1, 0), lines
    turns = {7: (1, 0), 8: (1, 1), 9: (0, 1), 10: (0, 0), 11: (1, 1), 12: (0, 1)}
    for i, wanted in turns.items():
        assert red(size[i][0]) == wanted, (i, red(size[i][0]))
    assert min(Image.open(root / size[1][0]).getpixel((250, 100))) > 250


def check_heic(folder, root, run):
    corner(Image.new('RGB', (800, 600), (0, 0, 255))).save(folder / 'camera.png')
    sources = []
    for depth in (8, 10, 12):
        source = folder / f'camera-{depth}.heic'
        rotate = ['-orient', 'RightTop'] if depth == 12 else []
        subprocess.run(['magick', '-limit', 'thread', '2', folder / 'camera.png',
                        '-depth', str(depth), '-quality', '85', *rotate, source], check=True)
        data = source.read_bytes()
        # Check the actual HEVC configuration (bitDepthLumaMinus8), not the extension.
        assert 8 + (data[data.index(b'hvcC') + 21] & 7) == depth
        if rotate:
            assert b'irot' in data
        sources.append(source)
    damaged = folder / 'broken.heic'
    damaged.write_bytes(sources[-1].read_bytes()[:56])
    lines, note = run(folder, root, [*sources, damaged])
    print('HEIC 8/10/12', note)
    assert len(lines) == 4 and lines[-1] == 'error format', lines
    written = set()
    for index, line in enumerate(lines[:3]):
        fields = line.split()
        assert len(fields) == 8, lines
        for offset, size in [(0, (800, 600)), (4, (512, 384))]:
            path = root / fields[offset]
            written.add(path)
            assert hashlib.sha256(path.read_bytes()).hexdigest() == path.stem
            with Image.open(path) as picture:
                expected = size[::-1] if index == 2 else size
                assert picture.size == expected, (picture.size, expected)
                assert picture.format == 'JPEG' and not picture.getexif()
                x = expected[0] - 21 if index == 2 else 20
                assert picture.getpixel((x, 20))[0] > 200 and picture.getpixel((300, 200))[2] > 200
    assert set(root.iterdir()) == written


parser = argparse.ArgumentParser(description=__doc__)
where = parser.add_mutually_exclusive_group()
where.add_argument('--android', metavar='SERIAL')
where.add_argument('--web', action='store_true')
parser.add_argument('--heic', action='store_true', help='test HEIC with ImageMagick and a truncated file')
options = parser.parse_args()
with tempfile.TemporaryDirectory(prefix='ziran-photos-') as directory:
    work = Path(directory)
    output = work / 'root'
    output.mkdir()
    if options.heic:
        if options.web:
            parser.error('--heic tests native photo providers only')
        from functools import partial
        check_heic(work, output, partial(android, options.android) if options.android else linux)
        raise SystemExit(0)
    pictures = samples(work)
    if options.web:
        result, note = web(output, pictures)
    elif options.android:
        result, note = android(options.android, work, output, pictures)
    else:
        result, note = linux(work, output, pictures)
    check(result, output, not options.web)
print(f'pictures are upright, bounded, flat and without metadata ({note})')
