# Copyright 1999-2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

EAPI=8

inherit autotools

DESCRIPTION="Borland-style programming environment and editor for console and X11"
HOMEPAGE="https://codeberg.org/mendezr/xwpe"
# Source tarball is placed in DISTDIR by CI; emerge unpacks from there.
SRC_URI="xwpe-${PV}.tar.gz"

LICENSE="GPL-2"
SLOT="0"
KEYWORDS="~amd64 ~x86"
IUSE="X gpm"

RDEPEND="
	dev-libs/json-c:=
	>=dev-libs/libpcre2-10.42:=
	dev-libs/libvterm
	dev-libs/wayland
	sys-libs/ncurses:=
	x11-libs/libxkbcommon
	virtual/zlib
	X? (
		x11-libs/cairo
		x11-libs/libX11
		x11-libs/libXft
		x11-libs/pango
	)
	gpm? ( sys-libs/gpm )
"
DEPEND="${RDEPEND}"
BDEPEND="
	dev-libs/wayland-protocols
	dev-util/wayland-scanner
	virtual/pkgconfig
	sys-apps/texinfo
"

src_prepare() {
	default
	# The tarball comes from git archive: configure.ac, no configure.
	eautoreconf
}

src_configure() {
	# Build with AI assistant and native Wayland backend enabled
	econf \
		$(use_with X x) \
		$(use_with gpm) \
		--enable-ai \
		--with-wayland
}

src_test() {
	emake check
}