# PNG → [너비][높이][BGRA] (프로그램에 그대로 넣기 위한 형태)
import struct
from PIL import Image
for n in ('icons', 'logo'):
    im = Image.open(f'assets/{n}.png').convert('RGBA'); r, g, b, a = im.split()
    open(f'assets/{n}.bin', 'wb').write(struct.pack('<ii', *im.size) + Image.merge('RGBA', (b, g, r, a)).tobytes())
