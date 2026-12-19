# update: "make" builds the CLI and libupdate.a; "make test" runs every test
# (C under AddressSanitizer and UBSan, then Go); "make release VERSION=X.Y.Z" releases.
CC      ?= cc
CFLAGS  ?= -O2
WARN     = -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror
# -O0: GCC takes 35 seconds over monocypher.c's checks at -O1, and half a second here.
SAN      = -g -O0 -fsanitize=address,undefined -fno-omit-frame-pointer
PREFIX  ?= /usr/local
VERSION ?= 0.0.0
VERSION_TAG = $(if $(filter command line,$(origin VERSION)),$(VERSION),)

LIB      = c/lib/update.c c/lib/crypto.c c/vendor/monocypher/monocypher.c c/vendor/monocypher/monocypher-ed25519.c
CLI      = c/cli/main.c c/cli/sys.c
HEADERS  = c/lib/update.h c/cli/sys.h

all: update libupdate.a

update: $(CLI) $(LIB) $(HEADERS)
	$(CC) $(WARN) $(CFLAGS) $(LDFLAGS) -DUPDATE_VERSION='"$(VERSION)"' -o $@ $(CLI) $(LIB)

libupdate.a: $(LIB) c/lib/update.h
	rm -rf build/lib && mkdir -p build/lib
	cd build/lib && $(CC) $(WARN) $(CFLAGS) -c $(addprefix ../../,$(LIB))
	$(AR) rcs $@ build/lib/*.o

test: $(CLI) $(LIB) $(HEADERS) c/tests/unit.c c/tests/conformance.c c/tests/describe.h
	mkdir -p build
	$(CC) $(WARN) $(SAN) -o build/unit c/tests/unit.c $(LIB)
	$(CC) $(WARN) $(SAN) -o build/conformance c/tests/conformance.c $(LIB)
	$(CC) $(WARN) $(SAN) -o build/update-san $(CLI) $(LIB)
	./build/unit
	./build/conformance conformance
	./c/tests/e2e.sh ./build/update-san
	if command -v go >/dev/null; then cd go && go test -race ./...; else echo "go isn't installed; skipped the Go tests"; fi

# Give the C core (under AddressSanitizer and UBSan) and the Go package the same random input,
# and fail when they disagree. Needs Linux and GCC. Go doesn't see a changed C file; CORE tells it.
FUZZTIME ?= 30s
CORE = $(shell cat $(LIB) c/lib/update.h c/tests/describe.h | cksum | cut -d' ' -f1)
fuzz:
	rm -rf build/fuzz && mkdir -p build/fuzz
	cd build/fuzz && gcc $(WARN) $(SAN) -fno-sanitize-recover=all -c $(addprefix ../../,$(LIB)) && ar rcs libcore.a *.o
	set -e; cd go; for target in FuzzPolicy FuzzRelease FuzzOpen FuzzDecide; do \
	CC=gcc CGO_CFLAGS="-g -O1 -DCORE=$(CORE)" CGO_LDFLAGS="$(CURDIR)/build/fuzz/libcore.a -lubsan" \
	go test -asan -tags fuzz -run '^$$' -fuzz "^$$target$$" -fuzztime $(FUZZTIME) .; done

# Check BOT_TOKEN in GitHub Actions, where the secret is, without changing anything.
token:
	gh workflow run token.yml --ref main
	sleep 5
	run=$$(gh run list --workflow token.yml --event workflow_dispatch --limit 1 --json databaseId -q '.[0].databaseId'); \
	status=0; gh run watch "$$run" --exit-status >/dev/null || status=$$?; \
	gh run view "$$run" --log | sed -n 's/.*\(BOT_TOKEN: .*\)/\1/p' | sort -u; exit $$status

# Write vVERSION's notes, then dispatch the Release workflow, which tags and publishes it.
release:
	.github/release/release.sh $(VERSION_TAG)

install: update
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 update $(DESTDIR)$(PREFIX)/bin/update

clean:
	rm -rf update libupdate.a build

# update is always rebuilt (about a second), so VERSION=... always takes effect.
.PHONY: all update test fuzz release install clean token
