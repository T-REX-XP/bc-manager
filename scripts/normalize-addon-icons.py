"""Render distribution icons with the Weather tile's exact rounded alpha mask."""
from pathlib import Path
from shutil import copyfile
from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'artwork/addons'
SITE = ROOT / 'site/icons'
HANDSET = ROOT / 'src/native/bcm-manager/assets/packages'
MASK = Image.open(SITE / 'weather.png').convert('RGBA').getchannel('A')
assert MASK.size == (128, 128)

# Backgrounds fill the tile to its edge. They keep transparent source corners
# from showing as dark squares after Cascades scales the image.
TILES = {
    'geolocation': ((0, 70, 65), 124),
    'uds-register': ((18, 100, 131), 128),
    'vpn-profile-sync': ((59, 83, 111), 128),
}

for folder in (SITE, HANDSET):
    folder.mkdir(parents=True, exist_ok=True)
    copyfile(SOURCE / 'bbid.png', folder / 'bbid.png')

for name, (background, artwork_size) in TILES.items():
    source = Image.open(SOURCE / (name + '.png')).convert('RGBA')
    visible = source.getchannel('A').point(lambda alpha: 255 if alpha > 10 else 0)
    bounds = visible.getbbox()
    assert bounds, f'{name}: empty artwork'
    if name in ('uds-register', 'vpn-profile-sync'):
        # These 96px assets had a second inset rounded tile. Keep only the
        # central symbol and background, then use the shared outer silhouette.
        artwork = source.crop((12, 12, 84, 84)).resize((128, 128), Image.Resampling.LANCZOS)
    else:
        artwork = source.crop(bounds)
        artwork.thumbnail((artwork_size, artwork_size), Image.Resampling.LANCZOS)
    result = Image.new('RGBA', (128, 128), background + (255,))
    result.alpha_composite(artwork, ((128 - artwork.width) // 2, (128 - artwork.height) // 2))
    result.putalpha(MASK)
    assert ImageChops.difference(result.getchannel('A'), MASK).getbbox() is None
    for folder in (SITE, HANDSET):
        result.save(folder / (name + '.png'), optimize=True)
    print(f'{name}: 128x128, Weather alpha mask')
