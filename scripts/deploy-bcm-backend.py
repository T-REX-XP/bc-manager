"""Render or deploy the BCM backend through Docker Compose or an existing Dokploy service."""
import argparse
import datetime
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('bcm_compose', Path(__file__).with_name('render-bcm-compose.py'))
renderer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(renderer)


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class HTTPFailure(ValueError):
    def __init__(self, code):
        self.code = code
        super().__init__('Deployment HTTP request failed: ' + str(code))


def origin(value, local=False):
    parsed = urllib.parse.urlsplit(value)
    if (parsed.scheme != 'https' and not (local and parsed.scheme == 'http' and parsed.hostname == '127.0.0.1')) or not parsed.hostname or parsed.username or parsed.password or parsed.path not in ('', '/') or parsed.query or parsed.fragment:
        raise ValueError('Use a bare HTTPS origin (HTTP is allowed only for the local loopback check).')
    return value.rstrip('/')


def request(url, body=None, key=None):
    headers = {'Accept': 'application/json'}
    if key:
        headers['x-api-key'] = key
    data = None if body is None else json.dumps(body).encode()
    if data is not None:
        headers['Content-Type'] = 'application/json'
    try:
        with urllib.request.build_opener(NoRedirect()).open(urllib.request.Request(url, data=data, headers=headers), timeout=30) as response:
            raw = response.read(4 * 1024 * 1024 + 1)
            if len(raw) > 4 * 1024 * 1024:
                raise ValueError('Deployment API response exceeds 4 MiB.')
            return raw, response.headers
    except urllib.error.HTTPError as error:
        # Response bodies can contain environment values. Never print them.
        raise HTTPFailure(error.code) from None


def catalog_before(base, first_deployment=False):
    try:
        raw, _ = request(base + '/api/v1/catalog')
        return hashlib.sha256(raw).hexdigest()
    except HTTPFailure as error:
        if error.code in (404, 503):
            return None  # A ready but unpublished service has no catalog yet.
        raise
    except OSError:
        if first_deployment:
            return None
        raise


def check_service(base, previous, service_version):
    health, headers = request(base + '/healthz')
    if json.loads(health).get('status') != 'ok' or headers.get('X-Service-ID') != 'bcm' or headers.get('X-Service-Version') != service_version:
        raise ValueError('The deployed BCM service identity/version is not healthy.')
    schema, _ = request(base + '/api/v1/openapi.json')
    if schema != (ROOT / 'src/bcm-backend/openapi.json').read_text('utf-8').encode():
        raise ValueError('The public endpoint does not expose the deployed source contract.')
    if previous:
        raw, _ = request(base + '/api/v1/catalog')
        if hashlib.sha256(raw).hexdigest() != previous:
            raise ValueError('The existing signed catalog changed during backend deployment; inspect the retained volume.')


def wait_service(base, previous, service_version, timeout):
    deadline = time.monotonic() + min(timeout, 30)
    while True:
        try:
            check_service(base, previous, service_version)
            return
        except (ValueError, OSError):
            if time.monotonic() >= deadline:
                raise
            time.sleep(2)  # Allow container health and the public proxy to converge.


def docker(args, *command, environment=None, capture=False):
    invocation = ['docker'] + (['--context', args.docker_context] if args.docker_context else []) + list(command)
    return subprocess.run(invocation, env=environment, check=True, text=True, stdout=subprocess.PIPE if capture else None)


def deploy_compose(args, model, directory):
    token = args.token_file.read_text('ascii').strip()
    if not re.fullmatch(r'[A-Za-z0-9_-]{32,128}', token):
        raise ValueError('The publishing token must contain 32–128 URL-safe characters.')
    base = origin('http://127.0.0.1:' + str(args.port), True) if args.local else origin(args.origin)
    if args.local:
        context = args.docker_context or docker(args, 'context', 'show', capture=True).stdout.strip()
        endpoint = json.loads(docker(args, 'context', 'inspect', context, capture=True).stdout)[0]['Endpoints']['docker']['Host']
        if not endpoint.startswith(('npipe://', 'unix://')) or os.environ.get('DOCKER_HOST'):
            raise ValueError('--local requires a local Docker engine; use Compose mode with --origin for a remote engine.')
        model['services']['bcm']['ports'] = ['127.0.0.1:' + str(args.port) + ':8080']
        model['services']['bcm']['labels'] = {'traefik.enable': 'false'}
        model['networks']['dokploy-network'] = {'name': args.project + '-local'}
    config = directory / 'compose.json'
    config.write_text(json.dumps(model, indent=2) + '\n', encoding='utf-8')
    env = dict(os.environ, BCM_PUBLISH_TOKEN=token, BCM_SERVICE_VERSION=args.service_version)
    command = ('compose', '-p', args.project, '-f', str(config))
    docker(args, *command, 'config', '--quiet', environment=env)
    previous = catalog_before(base, args.local or args.first_deployment)
    docker(args, *command, 'up', '-d', '--build', '--wait', '--wait-timeout', str(args.timeout), environment=env)
    wait_service(base, previous, args.service_version, args.timeout)
    return {'target': 'local-compose' if args.local else 'compose', 'project': args.project, 'origin': base, 'catalogPreserved': bool(previous)}


def deploy_dokploy(args, model, directory):
    base = origin(args.url)
    public = origin(args.origin)
    key = args.api_key_file.read_text('ascii').strip()
    if not key or len(key) > 4096 or any(ord(c) < 33 or ord(c) > 126 for c in key):
        raise ValueError('Supply the existing Dokploy API key through a private file.')
    query = urllib.parse.urlencode({'composeId': args.compose_id})
    def api(route, body=None):
        return json.loads(request(base + '/api/' + route, body, key)[0])
    current = api('compose.one?' + query)
    if current.get('appName') != args.app_name or current.get('sourceType') != 'raw' or current.get('composeType') != 'docker-compose':
        raise ValueError('The selected Dokploy service does not match the requested existing Raw Compose application.')
    import yaml
    old = yaml.safe_load(current['composeFile'])
    if set(old.get('services', {})) != {'bcm'} or old['services']['bcm'].get('volumes') != model['services']['bcm']['volumes'] or old.get('volumes') != model['volumes']:
        raise ValueError('Refusing to replace another service or change BCM persistent storage.')
    environment = current.get('env') or ''
    configured = dict(line.split('=', 1) for line in environment.splitlines() if '=' in line and not line.lstrip().startswith('#'))
    if not re.fullmatch(r'[A-Za-z0-9_-]{32,128}', configured.get('BCM_PUBLISH_TOKEN', '').strip().strip('"\'')):
        raise ValueError('Configure BCM_PUBLISH_TOKEN in this Dokploy service before deployment; this tool preserves its environment.')
    if configured.get('BCM_SERVICE_VERSION', '1.1.0').strip().strip('"\'') != args.service_version:
        raise ValueError('BCM_SERVICE_VERSION in Dokploy must match --service-version.')
    if key in current['composeFile'] or configured['BCM_PUBLISH_TOKEN'].strip().strip('"\'') in current['composeFile']:
        raise ValueError('The old Compose embeds a credential; move it to the service environment before deployment.')
    deployments = api('deployment.allByCompose?' + query)
    if any(row.get('status') == 'running' for row in deployments):
        raise ValueError('A Dokploy deployment is already running for this service.')
    before = {row['deploymentId'] for row in deployments}
    previous = catalog_before(public, args.first_deployment)
    # Preserve the prior Compose only; never persist the response's environment/API credentials.
    (directory / 'previous-compose.txt').write_text(current['composeFile'], encoding='utf-8')
    title = 'BC Manager backend ' + args.service_version + ' ' + uuid.uuid4().hex[:12]
    api('compose.update', {'composeId': args.compose_id, 'composeFile': json.dumps(model, indent=2)})
    api('compose.deploy', {'composeId': args.compose_id, 'title': title, 'freshVolumes': False})
    deadline = time.monotonic() + args.timeout
    while time.monotonic() < deadline:
        rows = api('deployment.allByCompose?' + query)
        ours = [row for row in rows if row['deploymentId'] not in before and row.get('title') == title]
        if ours:
            row = ours[0]
            status = row.get('status')
            if status in ('error', 'cancelled'):
                raise ValueError('Dokploy deployment ' + status + '; inspect its deployment log. Previous Compose is retained locally.')
            if status == 'done':
                wait_service(public, previous, args.service_version, args.timeout)
                return {'target': 'dokploy', 'composeId': args.compose_id, 'appName': args.app_name, 'deploymentId': row['deploymentId'], 'origin': public, 'catalogPreserved': bool(previous)}
            if status != 'running':
                raise ValueError('Unknown Dokploy deployment status.')
        time.sleep(2)
    raise ValueError('Timed out waiting for the Dokploy deployment; inspect it before retrying. No rollback or volume removal was attempted.')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', choices=['render', 'compose', 'dokploy'])
    parser.add_argument('--public-key', type=Path, required=True)
    parser.add_argument('--output', type=Path, help='New deployment directory; defaults to a unique directory under dist/bcm-backend.')
    parser.add_argument('--service-version', default='1.1.0')
    parser.add_argument('--origin', default='https://bcm.blackcurrant.cloud')
    parser.add_argument('--timeout', type=int, default=600)
    parser.add_argument('--project')
    parser.add_argument('--token-file', type=Path)
    parser.add_argument('--docker-context')
    parser.add_argument('--local', action='store_true')
    parser.add_argument('--first-deployment', action='store_true', help='Allow the public endpoint to be unreachable before first provisioning.')
    parser.add_argument('--port', type=int, default=18083)
    parser.add_argument('--url', help='Dokploy HTTPS origin.')
    parser.add_argument('--compose-id')
    parser.add_argument('--app-name')
    parser.add_argument('--api-key-file', type=Path)
    args = parser.parse_args(argv)
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}', args.service_version) or not 1 <= args.port <= 65535 or not 1 <= args.timeout <= 3600:
        parser.error('Invalid service version, port or timeout.')
    if args.target == 'compose' and (not args.token_file or not args.project or not re.fullmatch('[a-z0-9][a-z0-9_-]{0,62}', args.project)):
        parser.error('Compose requires --token-file and an explicit safe --project name (reuse the existing project when updating).')
    if args.target == 'dokploy' and not all((args.url, args.compose_id, args.app_name, args.api_key_file)):
        parser.error('Dokploy requires --url, --compose-id, --app-name and --api-key-file.')
    directory = args.output or ROOT / 'dist/bcm-backend' / ('deployment-' + uuid.uuid4().hex)
    directory = directory.resolve()
    try:
        model = renderer.render(args.public_key)
        directory.mkdir(mode=0o700, parents=True, exist_ok=False)
        (directory / 'compose.json').write_text(json.dumps(model, indent=2) + '\n', encoding='utf-8')
        result = {'target': 'render', 'deployed': False}
        if args.target == 'compose':
            result = dict(deploy_compose(args, model, directory), deployed=True)
        elif args.target == 'dokploy':
            result = dict(deploy_dokploy(args, model, directory), deployed=True)
        result.update(checkedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(), serviceVersion=args.service_version,
                      composeSha256=hashlib.sha256((directory / 'compose.json').read_bytes()).hexdigest())
        (directory / 'deployment.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(dict(result, directory=str(directory))))
        return 0
    except (ValueError, KeyError, TypeError, OSError, ImportError, subprocess.CalledProcessError) as error:
        # Docker errors include argument names, never the secret environment values.
        parser.exit(1, 'BCM backend deployment failed: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
