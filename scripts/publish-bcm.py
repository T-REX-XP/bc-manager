"""Upload an already-signed BCM public directory; the backend needs no signing key."""
import argparse
import base64
import hashlib
import http.client
import json
import re
from pathlib import Path
import ssl
from urllib.parse import urlsplit
import uuid


def upload(directory, origin, token):
    if not re.fullmatch(r'[A-Za-z0-9_-]{32,128}', token):
        raise ValueError('A valid private developer publishing token is required.')
    url = urlsplit(origin)
    if url.scheme != 'https' or not url.hostname or url.path not in ('', '/') or url.username or url.password or url.query or url.fragment:
        raise ValueError('Supply a bare HTTPS backend origin.')
    raw = (directory / 'catalog.json').read_bytes()
    document = json.loads(base64.b64decode(json.loads(raw)['payload'], validate=True))
    fields = [('catalog', 'catalog.json', raw)]
    for package in document['packages']:
        name = urlsplit(package['url']).path.rsplit('/', 1)[1]
        if Path(name).name != name or '/' in name or '\\' in name:
            raise ValueError('Unsafe package filename.')
        path = directory / name
        if path.stat().st_size != package['size'] or hashlib.sha256(path.read_bytes()).hexdigest() != package['sha256']:
            raise ValueError('Public package checksum mismatch: ' + package['name'])
        fields.append((package['name'], name, path))
    probe = http.client.HTTPSConnection(url.hostname, url.port or 443, timeout=30, context=ssl.create_default_context())
    try:
        probe.request('GET', '/api/v1/catalog')
        response = probe.getresponse(); current = response.read(1024 * 1024 + 1)
        if response.status == 200 and len(current) <= 1024 * 1024:
            old = json.loads(current)
            if base64.b64decode(old['payload'], validate=True) == base64.b64decode(json.loads(raw)['payload'], validate=True):
                return {'status': 'already published', 'sequence': document['sequence']}
    finally: probe.close()
    boundary = 'bcm-' + uuid.uuid4().hex
    parts = []
    length = 0
    for name, filename, source in fields:
        header = (f'--{boundary}\r\nContent-Disposition: form-data; name="{name}"; filename="{filename}"\r\n'
                  'Content-Type: application/octet-stream\r\n\r\n').encode('ascii')
        size = len(source) if isinstance(source, bytes) else source.stat().st_size
        parts.append((header, source)); length += len(header) + size + 2
    ending = f'--{boundary}--\r\n'.encode('ascii'); length += len(ending)
    connection = http.client.HTTPSConnection(url.hostname, url.port or 443, timeout=600, context=ssl.create_default_context())
    try:
        connection.putrequest('POST', '/api/v1/releases')
        connection.putheader('Content-Type', 'multipart/form-data; boundary=' + boundary)
        connection.putheader('Authorization', 'Bearer ' + token)
        connection.putheader('Content-Length', str(length)); connection.endheaders()
        for header, source in parts:
            connection.send(header)
            if isinstance(source, bytes): connection.send(source)
            else:
                with source.open('rb') as stream:
                    while chunk := stream.read(256 * 1024): connection.send(chunk)
            connection.send(b'\r\n')
        connection.send(ending)
        response = connection.getresponse(); body = response.read(65536)
        if response.status not in (200, 201):
            raise ValueError('Backend rejected publication: HTTP ' + str(response.status) + ' ' + body.decode('utf-8', errors='replace'))
        return json.loads(body)
    finally: connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--origin', default='https://bcm.blackcurrant.cloud')
    parser.add_argument('--token-file', type=Path, required=True, help='Private developer publishing token; never embedded in the app')
    args = parser.parse_args()
    try: print(json.dumps(upload(args.directory, args.origin, args.token_file.read_text('ascii').strip())))
    except (ValueError, OSError, KeyError, http.client.HTTPException) as error: parser.exit(1, str(error) + '\n')
