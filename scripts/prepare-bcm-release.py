"""Prepare a signed public BCM release from a matched private patch.zip, without extracting private bridge identities."""
import argparse
import importlib.util
from pathlib import Path
import tempfile
import zipfile

spec = importlib.util.spec_from_file_location('bcm_feed', Path(__file__).with_name('bcm-feed.py'))
feed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feed)


def prepare(bundle_path, packages, version, sequence, notes, signing_key, output, previous=None, package_versions=None, package_icons=None, author=None, package_authors=None,
            package_dependencies=None, retain_previous=False, required_sources=None, legacy_dependencies=False):
    if not packages or not all(feed.NAME.fullmatch(name) for name in packages):
        raise ValueError('Select valid package names.')
    with tempfile.TemporaryDirectory(prefix='bcm-release-') as scratch:
        release = Path(scratch)
        (release / 'dist').mkdir()
        with zipfile.ZipFile(bundle_path) as bundle:
            for name in ['release.json', 'SHA256SUMS', *['dist/' + n + '.zip' for n in packages]]:
                if bundle.namelist().count(name) != 1:
                    raise ValueError('Missing or duplicate bundle entry: ' + name)
                limit = feed.MAX_ARCHIVE if name.endswith('.zip') else 1024 * 1024
                if bundle.getinfo(name).file_size > limit:
                    raise ValueError('Bundle entry exceeds its size limit: ' + name)
                (release / name).write_bytes(bundle.read(name))
        return feed.publish(release, packages, 'https://bcm.blackcurrant.cloud/packages', version, sequence,
                            notes, signing_key, output, previous_catalog=previous, package_versions=package_versions, package_icons=package_icons,
                            author=author, package_authors=package_authors,
                            package_dependencies=package_dependencies, retain_previous=retain_previous,
                            required_sources=required_sources, legacy_dependencies=legacy_dependencies)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bundle', type=Path, required=True)
    parser.add_argument('--packages', nargs='+', default=['bbid', 'appworld', 'geolocation', 'weather', 'maps'])
    parser.add_argument('--version', required=True)
    parser.add_argument('--sequence', type=int, required=True)
    parser.add_argument('--notes', type=Path, required=True)
    parser.add_argument('--signing-key', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--previous-catalog', type=Path)
    parser.add_argument('--package-version', action='append', default=[], metavar='NAME=VERSION')
    parser.add_argument('--package-icon', action='append', default=[], metavar='NAME=PNG')
    parser.add_argument('--author', help='Default package creator credit; per-package values take precedence.')
    parser.add_argument('--package-author', action='append', default=[], metavar='NAME=AUTHOR')
    parser.add_argument('--package-dependencies', action='append', default=[], metavar='NAME=DEP[@MIN_VERSION],DEP',
                        help='Required packages, optionally with @MIN_VERSION. Bare names use their catalog version; NAME= makes a package standalone.')
    parser.add_argument('--retain-previous', action='store_true')
    parser.add_argument('--legacy-dependencies', action='store_true',
                        help='Use dependency names only for a backend that does not accept requires_versions.')
    parser.add_argument('--required-sources', type=Path, metavar='FILE',
                        help='JSON mapping from selected package names to OEM recipe source paths and SHA-256 hashes.')
    args = parser.parse_args()
    try:
        print(prepare(args.bundle, args.packages, args.version, args.sequence, args.notes.read_text('utf-8'),
                      args.signing_key, args.output, args.previous_catalog,
                      dict(item.split('=', 1) for item in args.package_version),
                      dict(item.split('=', 1) for item in args.package_icon), args.author,
                      dict(item.split('=', 1) for item in args.package_author),
                      {name: values.split(',') if values else [] for name, values in
                       (item.split('=', 1) for item in args.package_dependencies)}, args.retain_previous,
                      feed.load_required_sources(args.required_sources), args.legacy_dependencies))
    except (ValueError, OSError, KeyError, zipfile.BadZipFile, feed.subprocess.CalledProcessError) as error:
        parser.exit(1, 'Release preparation failed: ' + str(error) + '\n')
