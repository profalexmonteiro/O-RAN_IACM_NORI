FROM golang:1.21-alpine AS builder
WORKDIR /src
COPY go.mod ./
COPY *.go ./
RUN go test -v ./... && CGO_ENABLED=0 go build -o /out/sdl-observer .

FROM alpine:3.19
RUN apk add --no-cache ca-certificates
COPY --from=builder /out/sdl-observer /usr/local/bin/sdl-observer
EXPOSE 6379 8081
ENTRYPOINT ["/usr/local/bin/sdl-observer"]
