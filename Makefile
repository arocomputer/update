# update: "make" builds the CLI and libupdate.a; "make test" runs every test
# under AddressSanitizer and UBSan; "make release VERSION=X.Y.Z" releases.
CC      ?= cc
CFLAGS  ?= -O2
WARN     = -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror
SAN      = -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
PREFIX  ?= /usr/local
VERSION ?= 0.0.0
VERSION_TAG = $(if $(filter command line,$(origin VERSION)),$(VERSION),)

LIB      = lib/update.c lib/crypto.c vendor/monocypher/monocypher.c vendor/monocypher/monocypher-ed25519.c
CLI      = cli/main.c cli/sys.c
HEADERS  = lib/update.h cli/sys.h

all: update libupdate.a

update: $(CLI) $(LIB) $(HEADERS)
	$(CC) $(WARN) $(CFLAGS) $(LDFLAGS) -DUPDATE_VERSION='"$(VERSION)"' -o $@ $(CLI) $(LIB)

libupdate.a: $(LIB) lib/update.h
	rm -rf build/lib && mkdir -p build/lib
	cd build/lib && $(CC) $(WARN) $(CFLAGS) -c $(addprefix ../../,$(LIB))
	$(AR) rcs $@ build/lib/*.o

test: $(CLI) $(LIB) $(HEADERS) tests/unit.c tests/conformance.c
	mkdir -p build
	$(CC) $(WARN) $(SAN) -o build/unit tests/unit.c $(LIB)
	$(CC) $(WARN) $(SAN) -o build/conformance tests/conformance.c $(LIB)
	$(CC) $(WARN) $(SAN) -o build/update-san $(CLI) $(LIB)
	./build/unit
	./build/conformance conformance
	./tests/end-to-end.sh ./build/update-san

# Tag and push vVERSION; the Release workflow does the rest.
release:
	.github/release/tag.sh $(VERSION_TAG)

install: update
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 update $(DESTDIR)$(PREFIX)/bin/update

clean:
	rm -rf update libupdate.a build

# update is always rebuilt (about a second), so VERSION=... always takes effect.
.PHONY: all update test release install clean
