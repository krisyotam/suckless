PREFIX = /usr/local
MANPREFIX = $(PREFIX)/share/man
CEFINC = /usr/include/cef
CEFLIB = /usr/lib/cef

CPPFLAGS = -D_POSIX_C_SOURCE=200809L -DCEF_API_VERSION=15800 \
	-DCEFLIB=\"$(CEFLIB)\" -isystem $(CEFINC)
CFLAGS = -std=c99 -Wall -Wextra -Wno-unused-parameter -Os \
	$(shell pkg-config --cflags gtk+-3.0 | sed "s@-I@-isystem @g")
LDLIBS = -L$(CEFLIB) -Wl,-rpath,$(CEFLIB) -lcef -lm \
	$(shell pkg-config --libs gtk+-3.0 x11)
