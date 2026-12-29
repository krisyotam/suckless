include config.mk

OBJ = surf.o keys.o search.o extensions.o actions.o
SAFECC = safecc
keys.o actions.o extensions.o search.o: CC = $(SAFECC)

surf: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

surf.o: keys.h actions.h extensions.h search.h
actions.o: actions.h
search.o: search.h engines.h types/search-glib.h
extensions.o: extensions.h types/ext-glib.h
keys.o test-keys.o: config.h keys.h

config.h:
	cp config.def.h $@

check: test-search test-extensions test-keys
	./test-search
	./test-extensions
	./test-keys

test-search.o: search.h
test-extensions.o: extensions.h
test-search: test-search.o search.o
test-extensions: test-extensions.o extensions.o
test-keys: test-keys.o keys.o
test-search test-extensions test-keys:
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs glib-2.0)

clean:
	rm -f surf $(OBJ) test-search test-search.o test-extensions test-extensions.o test-keys test-keys.o

install: surf
	install -Dm755 surf $(DESTDIR)$(PREFIX)/bin/surf
	install -Dm644 surf.1 $(DESTDIR)$(MANPREFIX)/man1/surf.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/surf $(DESTDIR)$(MANPREFIX)/man1/surf.1

.PHONY: check clean install uninstall
