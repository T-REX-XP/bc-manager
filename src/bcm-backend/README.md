# BCM update backend

The Compose service for BCM — BlackCurrant Manager serves signed catalogs,
package versions and immutable public downloads at https://bcm.blackcurrant.cloud.

See the [setup and maintenance runbook](../../docs/BCM_OPERATIONS.md) for
backend deployment and publishing, and the
[component reference](../../docs/BCM_MANAGER.md) for the service contract.
Only the RSA public key is deployed. The publisher signs release metadata locally;
the service verifies that signature and all package hashes before activation.
Every newly published package entry must include its own `author` creator credit.
It is signed, persisted with release history and returned by the package API.
Existing catalogs without author metadata remain readable during migration.

Use `go test ./...` and `go vet ./...` here. The root Compose files support the
existing Traefik network and an isolated loopback-only local deployment. The
Dokploy renderer builds the same canonical source through an inline Dockerfile.
