"""Render a self-contained Dokploy Raw Compose stack from the canonical backend."""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def render(public_key):
    import yaml
    model = yaml.safe_load((ROOT / 'docker-compose.bcm.yml').read_text('utf-8'))
    dockerfile = (ROOT / 'src/bcm-backend/Dockerfile').read_text('utf-8')
    embedded = []
    for name in ('go.mod', 'main.go', 'telemetry.go', 'openapi.json'):
        content = (ROOT / 'src/bcm-backend' / name).read_text('utf-8')
        marker = 'BCM_' + name.replace('.', '_').upper()
        if marker in content: raise ValueError('Heredoc delimiter collision.')
        embedded.append("COPY <<'" + marker + "' " + name + '\n' + content.rstrip('\n') + '\n' + marker)
    dockerfile = dockerfile.replace('COPY go.mod main.go telemetry.go openapi.json ./', '\n'.join(embedded))
    pem = public_key.read_text('ascii')
    if 'PRIVATE KEY' in pem or not pem.startswith('-----BEGIN PUBLIC KEY-----'):
        raise ValueError('Only the public release verification key can be deployed.')
    # Older server Compose runtimes cannot materialize configs.content for a
    # read-only service. This is a public trust anchor, so embed it as a regular
    # image file rather than requiring a runtime config/secret mount.
    dockerfile = dockerfile.replace('USER 10001:10001', "COPY <<'BCM_RELEASE_KEY' /run/config/release-key.pem\n" + pem.rstrip('\n') + '\nBCM_RELEASE_KEY\nUSER 10001:10001')
    model['services']['bcm']['build'] = {'context': '.', 'dockerfile_inline': dockerfile.replace('$', '$$')}
    model['services']['bcm'].pop('configs')
    model.pop('configs')
    return model


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--public-key', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(render(args.public_key), indent=2) + '\n', encoding='utf-8')
    print(args.output)
