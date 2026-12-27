"""Render simple BB10 action glyphs in the 8, 9, 10 and 12 ppd buckets."""
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1] / 'src/native/bcm-manager/assets/icons'


def draw_icon(name, ppd):
    size = ppd * 8
    scale = size / 72 * 4
    image = Image.new('RGBA', (size * 4, size * 4), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    def line(points, width=4):
        draw.line([(round(x * scale), round(y * scale)) for x, y in points],
                  fill='white', width=round(width * scale), joint='curve')
    def rect(box, width=4, radius=4):
        draw.rounded_rectangle(tuple(round(v * scale) for v in box), radius=round(radius * scale),
                               outline='white', width=round(width * scale))
    def ellipse(box, width=4):
        draw.ellipse(tuple(round(v * scale) for v in box), outline='white', width=round(width * scale))
    if name == 'install-bar':
        rect((17, 14, 55, 56), radius=5)
        line([(25, 27), (32, 27)]); line([(40, 27), (47, 27)])
        line([(25, 35), (32, 35)]); line([(40, 35), (47, 35)])
        line([(36, 41), (36, 52)]); line([(30, 47), (36, 53), (42, 47)])
    elif name == 'install-patch':
        rect((17, 15, 55, 56), radius=4)
        line([(26, 34), (32, 40), (44, 27)], width=5)
        line([(24, 48), (48, 48)])
    elif name == 'installation-log':
        rect((21, 14, 50, 56), radius=2)
        line([(27, 24), (43, 24)]); line([(27, 32), (43, 32)])
        line([(27, 40), (39, 40)]); line([(27, 48), (36, 48)])
    elif name == 'uninstall':
        rect((21, 23, 51, 56), radius=2)
        line([(18, 19), (54, 19)]); line([(29, 13), (43, 13)])
        line([(31, 31), (41, 46)]); line([(41, 31), (31, 46)])
    elif name == 'source':
        line([(31, 21), (21, 36), (31, 51)], width=5)
        line([(41, 21), (51, 36), (41, 51)], width=5)
        line([(39, 18), (33, 54)], width=4)
    elif name == 'support':
        ellipse((18, 18, 54, 54), width=5)
        ellipse((28, 28, 44, 44), width=4)
        line([(22, 22), (29, 29)], width=5)
        line([(50, 22), (43, 29)], width=5)
        line([(22, 50), (29, 43)], width=5)
        line([(50, 50), (43, 43)], width=5)
    target = ROOT if ppd == 9 else ROOT / f'{ppd}ppd'
    target.mkdir(parents=True, exist_ok=True)
    image.resize((size, size), Image.Resampling.LANCZOS).save(target / (name + '.png'))


for icon in ('install-bar', 'install-patch', 'installation-log', 'uninstall', 'source', 'support'):
    for bucket in (8, 9, 10, 12):
        draw_icon(icon, bucket)
