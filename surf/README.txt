surf -- simple webkit-based browser


surf is a simple web browser based on WebKit/GTK+.


REQUIREMENTS

  Building surf requires GTK 3, GCR 3 and WebKitGTK API 4.1 header files,
  including the web extension module. API 4.1 uses libsoup 3.

  Downloads require curl 7.73.0 or newer with an active OpenSSL backend
  supporting X25519MLKEM768 (OpenSSL 3.5 or newer). They require TLS 1.3
  and that hybrid group, allow only HTTPS including redirects, and fail
  on unsupported builds or peers without a classical retry. User curl
  configuration files are ignored. Cookie, referer and user-agent
  arguments and normal certificate verification are retained.

  Scheme-less non-file input and searches default to HTTPS. WebKit's
  preceding download-response request and browser traffic still use its
  networking backend policy. API 4.1 does not enforce TLS 1.3, hybrid-only
  groups or HTTPS-only redirects/subresources. Explicit HTTP browsing
  remains available. Curl's policy does not enforce a hybrid TLS leg to
  an HTTPS proxy. Hybrid key exchange does not make certificates or
  authentication post-quantum.

  In order to use the functionality of the url-bar, also install dmenu:
    http://tools.suckless.org/dmenu


INSTALLATION

  Edit config.mk to match your local setup (surf is installed into the
  /usr/local namespace by default).

  Afterwards enter the following command to build and install surf (if
  necessary as root):

    make clean install


RUNNING SURF

  surf [URI]

  See the manpage for further options.


RUNNING SURF IN TABBED

  For running surf in tabbed there is a script included in the
  distribution, which is run like this:

    surf-open.sh [URI]

  Further invocations of the script will run surf with the specified URI
  in this instance of tabbed.

  tabbed: http://tools.suckless.org/tabbed


LICENSE

  MIT
