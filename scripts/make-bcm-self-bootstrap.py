"""Package the BAR's worker-only AutoRoot setup archive."""
import argparse
from pathlib import Path
import zipfile


def build(stage: Path) -> Path:
    stage = stage.resolve()
    payloads = {
        'MANIFEST': b'Package-Id: bcm-manager\n',
        'init/bcm-worker': (stage / 'bcm-worker').read_bytes(),
        'init/config/package-verify.sh': (stage / 'config/package-verify.sh').read_bytes(),
        'init/config/release-key.pem': (stage / 'config/release-key.pem').read_bytes(),
        'init/trusted': b'bcm-worker\nconfig/package-verify.sh\n',
        'init/perms': (b'bcm-worker:0:0:755\nconfig/package-verify.sh:0:0:755\n'
                       b'config/release-key.pem:0:0:644\ntrusted:0:0:600\nperms:0:0:600\n'),
    }
    if not payloads['init/bcm-worker'].startswith(b'\x7fELF'):
        raise ValueError('BC Manager worker is not an ELF executable')
    if not payloads['init/config/release-key.pem'].startswith(b'-----BEGIN PUBLIC KEY-----'):
        raise ValueError('BC Manager release key must be public')
    output = stage / 'self-bootstrap.zip'
    with zipfile.ZipFile(output, 'x') as archive:
        for name, data in payloads.items():
            entry = zipfile.ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
            entry.create_system = 3
            entry.external_attr = 0o100600 << 16
            archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, required=True)
    print(build(parser.parse_args().stage))
