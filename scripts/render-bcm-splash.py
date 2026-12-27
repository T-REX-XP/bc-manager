#!/usr/bin/env python3
"""Export BC Manager's vector launch artwork using the PhotoCraft CLI."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

from PIL import Image, PngImagePlugin

ROOT = Path(__file__).resolve().parent.parent
NS = '{http://www.w3.org/2000/svg}'
SIZES = ((720, 720), (1440, 1440), (720, 1280), (768, 1280), (1280, 720), (1280, 768))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--photocraft', default=r'C:\Program Files\PhotoCraft\photocraft-cli.exe')
    parser.add_argument('--mark-only', action='store_true', help='Export only the high-resolution startup mark.')
    args = parser.parse_args()
    artwork = ROOT / 'src/native/bcm-manager/artwork/splash.svg'
    output = ROOT / 'src/native/bcm-manager/assets/splash'
    output.mkdir(parents=True, exist_ok=True)
    ET.register_namespace('', NS[1:-1])
    with tempfile.TemporaryDirectory(prefix='bc-manager-splash-') as temporary:
        for width, height in (() if args.mark_only else SIZES):
            svg = ET.fromstring(artwork.read_bytes())
            svg.set('width', str(width))
            svg.set('height', str(height))
            svg.set('viewBox', f'0 0 {width} {height}')
            background = svg.find(f'{NS}rect')
            background.set('width', str(width))
            background.set('height', str(height))
            svg.find(f'{NS}g').set('transform', f'translate({width / 2:g} {height / 2:g}) scale({min(width, height) / 720:.9f})')
            # PhotoCraft imports SVG text in document coordinates; keep the
            # wordmark outside transformed groups and position it explicitly.
            scale = min(width, height) / 720
            wordmark = svg.find(f'{NS}text')
            wordmark.set('x', f'{width / 2:g}')
            wordmark.set('y', f'{height / 2 + 128 * scale:g}')
            wordmark.set('font-size', f'{42 * scale:g}')
            source = Path(temporary) / f'splash-{width}x{height}.svg'
            source.write_bytes(ET.tostring(svg, encoding='utf-8', xml_declaration=True))
            destination = output / f'splash-{width}x{height}.png'
            result = subprocess.run([args.photocraft, 'convert', str(source), str(destination)], check=True, capture_output=True, text=True)
            if not destination.is_file():
                raise RuntimeError(f'PhotoCraft did not export {destination}: {result.stdout} {result.stderr}')
            with Image.open(destination) as image:
                image.load()
                if image.size != (width, height):
                    raise RuntimeError(f'Unexpected splash size: {image.size}')
                metadata = PngImagePlugin.PngInfo()
                metadata.add_text('Source', 'Original BC Manager artwork: src/native/bcm-manager/artwork/splash.svg; vector export with PhotoCraft CLI; scripts/render-bcm-splash.py')
                metadata.add_text('impeccable:prompt', f'Original BC Manager vector artwork from src/native/bcm-manager/artwork/splash.svg, exported at {width}x{height} with PhotoCraft CLI by scripts/render-bcm-splash.py. No generated imagery or BBM artwork.')
                image.save(destination, pnginfo=metadata, optimize=True)
            print(f'{destination.name}: {width}x{height}, {destination.stat().st_size} bytes')
        icon = ET.parse(ROOT / 'src/native/bcm-manager/assets/icons/bcm.svg').getroot()
        mark = ET.Element(NS + 'svg', {'width': '512', 'height': '512', 'viewBox': '0 0 512 512'})
        group = ET.SubElement(mark, NS + 'g', {'transform': 'translate(37.6470588235 0) scale(3.7647058824) translate(-20 -7)'})
        for child in list(icon):
            group.append(child)
        mark_source = Path(temporary) / 'launch-mark.svg'
        mark_source.write_bytes(ET.tostring(mark, encoding='utf-8', xml_declaration=True))
        mark_output = ROOT / 'src/native/bcm-manager/assets/icons/launch-mark.png'
        subprocess.run([args.photocraft, 'convert', str(mark_source), str(mark_output)], check=True, capture_output=True, text=True)
        with Image.open(mark_output) as image:
            image.load()
            if image.size != (512, 512):
                raise RuntimeError('Unexpected startup mark dimensions.')
            metadata = PngImagePlugin.PngInfo()
            origin = 'Original BC Manager artwork from assets/icons/bcm.svg; proportional transparent 512x512 vector export with PhotoCraft by scripts/render-bcm-splash.py.'
            metadata.add_text('Source', origin)
            metadata.add_text('impeccable:prompt', origin)
            image.save(mark_output, pnginfo=metadata, optimize=True)
        print(f'{mark_output.name}: 512x512, {mark_output.stat().st_size} bytes')


if __name__ == '__main__':
    main()
