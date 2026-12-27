FROM golang:1.26.5-bookworm@sha256:53eeac89074db483fdf0ab3be1df32bf6e47562263d2d0d6baa7f26acb4957dd AS build
WORKDIR /src
ENV CGO_ENABLED=0 GOTOOLCHAIN=local
COPY go.mod main.go telemetry.go openapi.json ./
RUN go build -trimpath -buildvcs=false -ldflags="-s -w" -o /out/bcm . && mkdir -p /out/data && touch /out/data/.keep

FROM scratch
COPY --from=build /out/bcm /bcm
COPY --from=build --chown=10001:10001 /out/data /data
USER 10001:10001
EXPOSE 8080
ENTRYPOINT ["/bcm"]
