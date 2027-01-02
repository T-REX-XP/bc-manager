"""Mirror the current patch ZIPs from GitHub releases into the Pages site.

BC Manager 1.1.0.143 and older and the desktop installer download from Pages and
refuse redirects. Newer versions download the release assets directly.
"""
import json
import shutil

import patch_releases as patches

registry = json.loads((patches.ROOT / 'registry/registry.json').read_text('utf-8'))
current = {(a['id'], a['version']) for a in registry['addons'] if a['artifact']}
destination = patches.ROOT / 'site/addons'
destination.mkdir(parents=True, exist_ok=True)
for row in patches.releases():
    if (row['id'], row['version']) in current:
        source = patches.fetch(row)
        shutil.copyfile(source, destination / source.name)
        print(f"Staged {source.name}: {row['size']} bytes")
