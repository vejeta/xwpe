SUBDIRS = docs

AUTOMAKE_OPTIONS = foreign

# --- Reproducible release tarballs ---
# "make dist" otherwise stamps the current date/time into the Texinfo
# @UPDATED line (via build-aux/mdate-sh) and into the per-file mtimes that
# tar records, so the tarball's sha256 changes on every run and downstream
# packagers (Debian, Fedora, openSUSE, Homebrew, the BSD ports) see a moving
# checksum. Pin every embedded timestamp to the last commit. A value already
# set in the environment still takes precedence.
SOURCE_DATE_EPOCH ?= $(shell git -C '$(top_srcdir)' log -1 --format=%ct 2>/dev/null)
# Export it ONLY when it is a real value.  Building from a release/archive tarball
# there is no .git, so the git command yields an EMPTY string; exporting
# SOURCE_DATE_EPOCH='' makes clang/gcc reject the build ("must be a non-negative
# decimal integer").  Packager builds (rpm, dpkg) set a valid value in the
# environment, which the ?= above keeps.  (A GNU-make $(if)/$(eval) one-liner,
# not an ifeq/endif block -- automake reserves `endif` for its own conditionals.)
$(if $(strip $(SOURCE_DATE_EPOCH)),$(eval export SOURCE_DATE_EPOCH))

# automake honours SOURCE_DATE_EPOCH for mdate-sh and zeroes the gzip header,
# but it does not pin the per-file mtimes in the dist tar; normalise them here
# so the archive is byte-for-byte stable across repeated "make dist" runs.
# gnu-ok: make dist is run on the maintainer's GNU host only
dist-hook:
	if test -n "$(SOURCE_DATE_EPOCH)"; then \
	  find "$(distdir)" -exec touch --no-dereference --date="@$(SOURCE_DATE_EPOCH)" {} + ; \
	fi

# --- Compiler flags ---
# gnu17 is required: the code uses K&R-compatible GNU extensions
#
# XWPE_WARNFLAGS holds the -Wno- flags this compiler knows (configure.ac
# probes each one); XWPE_DECLFLAG makes a call to an undeclared function an
# error on every compiler, old ones included (gcc 7 only warns by default).
# The check programs take TEST_CFLAGS: the same standard, declaration and
# format checks, without the editor's library flags.
TEST_CFLAGS = $(XWPE_STDFLAG) $(XWPE_DECLFLAG) $(XWPE_FORMATFLAGS)

AM_CFLAGS = $(XWPE_STDFLAG) $(XWPE_DECLFLAG) $(XWPE_FORMATFLAGS) $(XWPE_RESULTFLAG) \
  $(NCURSESW_CFLAGS) \
  $(X_CFLAGS) \
  $(XFT_CFLAGS) \
  $(CAIRO_CFLAGS) \
  $(PANGO_CFLAGS) \
  $(VTERM_CFLAGS) \
  $(JSONC_CFLAGS) \
  $(PCRE2_CFLAGS) \
  -DLIBRARY_DIR=\"$(pkglibdir)\" \
  -DWPE_CONTAIN_HELPER_DIR=\"$(pkglibexecdir)\" \
  -DXWPE_INFODIR=\"$(infodir)\" \
  $(XWPE_WARNFLAGS)

# Force-include config.h without modifying every .c file
AM_CPPFLAGS = -include config.h

# --- The single binary ---
bin_PROGRAMS = we

# The key reference is generated from the key table (we_bindings.c): this
# program prints docs/chapters/keys-generated.texi and the dump of a style's
# bindings.  make check compares its output with the files kept in the tree.
noinst_PROGRAMS = tools/keymap-texi
tools_keymap_texi_SOURCES = tools/keymap-texi.c we_bindings.c we_menus.c
tools_keymap_texi_CFLAGS = $(AM_CFLAGS)
# The menu rows without the editor's functions (we_menus.c, WPE_MENU_TABLE_ONLY).
tools_keymap_texi_CPPFLAGS = $(AM_CPPFLAGS) -DWPE_MENU_TABLE_ONLY

we_SOURCES = \
  we_main.c \
  we_block.c \
  we_lines.c \
  we_clip.c \
  we_unix.c \
  we_child.c \
  we_e_aus.c \
  we_edit.c \
  we_cancel.c \
  we_waitline.c \
  we_progrow.c \
  we_outtrim.c \
  we_pmsg.c \
  we_buffer.c \
  we_closed.c \
  we_winkind.c \
  we_lineend.c \
  we_write.c \
  we_far.c \
  we_walk.c \
  we_runhash.c \
  we_fileop.c \
  we_fl_fkt.c \
  we_fl_unix.c \
  we_hfkt.c \
  we_rowfind.c \
  we_rowfind_dialect.c \
  we_menue.c \
  we_menus.c \
  we_commands.c \
  we_cmdpal.c \
  we_menurows.c \
  we_mousedrain.c \
  we_termrelease.c \
  we_keymap.c \
  we_keydec.c \
  we_codeset.c \
  we_askkey.c \
  we_asktext.c \
  we_bindings.c \
  we_bars.c \
  we_mouse.c \
  we_click.c \
  we_rowkey.c \
  we_hold.c \
  we_opt.c \
  we_headers.c \
  we_startcmd.c \
  we_startplan.c \
  we_gdbtrust.c \
  we_path.c \
  we_places.c \
  we_endwork.c \
  we_rundir.c \
  we_treedrop.c \
  we_journal.c \
  we_procid.c \
  we_seen.c \
  we_read.c \
  we_number.c \
  we_progname.c \
  we_listsel.c \
  we_listorder.c \
  we_helpbuf.c \
  we_fmt.c \
  we_traceline.c \
  we_fit.c \
  we_errpat.c \
  we_optval.c \
  we_optline.c \
  we_optkeys.c \
  we_wind.c \
  we_prog.c \
  we_progn.c \
  we_synrow.c \
  we_symbols.c \
  we_symwin.c \
  we_brkmatch.c \
  we_builtlines.c \
  we_debug.c \
  we_debpath.c \
  we_javasrc.c \
  we_a68src.c \
  we_debsess.c \
  we_debreq.c \
  we_debkeys.c \
  we_gdbmi.c \
  WeString.c \
  WeSyntax.c \
  WeExpArr.c \
  WeLinux.c \
  we_term.c \
  we_render.c \
  we_fdloop.c \
  we_sessend.c \
  we_paint.c \
  we_layout.c \
  we_layout_desk.c \
  we_grid.c \
  we_grid_desk.c \
  we_testseam.c \
  we_testdump.c \
  we_trace.c \
  we_features.c \
  we_dap_proto.c \
  we_dap.c \
  we_bsp.c \
  we_lsp.c \
  we_lsp_pos.c

# --- What each optional feature adds, named once ---
# A source is listed under the conditional that builds it, so a build without
# the feature compiles no hollow object, and the same list is told to the test
# scripts (WPE_FEATURE_SOURCES, below) so that "this object is not here" is
# answered by name: not built here, or a blind scan.  The word before each
# list is the configure option's (see `we --version`).
X11_SOURCES     = we_xterm.c WeXterm.c we_xbackbuf.c we_xim.c
CAIRO_SOURCES   = we_render_cairo.c we_chrome.c
GPM_SOURCES     = we_gpm.c
VTERM_SOURCES   = we_vterm.c
WAYLAND_SOURCES = we_wayland.c we_render_wayland.c we_wlframe.c we_wlsock.c we_wlkeys.c we_wlaxis.c we_wlim.c
AI_SOURCES   = we_ai.c we_ai_gone.c we_ai_conn.c we_ai_http.c we_ai_egress.c we_ai_ui.c we_ai_budget.c we_ai_usage.c we_ai_loop.c we_ai_live.c we_ai_toolcall.c we_ai_toolwire.c we_ai_toolread.c we_ai_quote.c we_ai_box.c we_ai_diff.c we_ai_ws.c we_ai_wait.c we_ai_ckrec.c we_ai_ckfolder.c we_ai_kept.c we_ai_bits.c we_ai_ways.c we_ai_lines.c we_ai_rest.c we_ai_pace.c we_ai_openrun.c we_ai_ownnames.c we_ai_path.c we_ai_session.c we_ai_record.c we_contain.c we_contain_hold.c we_netroutes.c we_gitscan.c we_githolder.c we_homehold.c we_gitwatch.c we_gitfacts.c we_runmark.c we_ai_taint.c we_ai_instr.c we_ai_hostinit.c we_gitdoor.c we_gitlock.c we_gitserve.c we_gitset.c
AI_HOST_SOURCES = we_ai_host.c
AI_TESTS        = test_ai_conn test_ai_http test_ai_egress test_ai_egress_fuzz test_ai_ollama_fuzz test_ai_diff test_ai_opgen test_ai_box test_ai_path test_ai_path_limit test_ai_scope test_ai_session test_ai_contain test_ai_contain_face test_ai_contain_pin_fuzz test_ai_read_waits test_ai_scan_swap test_ai_ckrec test_ai_ownnames test_ai_tool_step test_ai_toolcall test_ai_toolcall_low test_ai_toolwire test_ai_toolread test_ai_budget test_ai_usage test_ai_loop test_ai_live test_ai_shell_quote test_ai_taint test_ai_record test_ai_gitacts test_ai_gitset test_ai_gitdoor
AI_TLS_CHECK    = test_ai_tls_live

if HAVE_X11
we_SOURCES += $(X11_SOURCES)
endif
if HAVE_CAIRO
we_SOURCES += $(CAIRO_SOURCES)
endif
if HAVE_LIBGPM
we_SOURCES += $(GPM_SOURCES)
endif
if HAVE_VTERM
we_SOURCES += $(VTERM_SOURCES)
endif

# The X libraries first: the -L of another library's folder (NetBSD's pkgsrc
# beside X11R7) put before them makes -lXft resolve there, to a second copy.
we_LDADD = \
  $(X_LIBS) \
  $(XFT_LIBS) \
  $(NCURSESW_LIBS) \
  $(CAIRO_LIBS) \
  $(PANGO_LIBS) \
  $(VTERM_LIBS) \
  $(JSONC_LIBS) \
  $(PCRE2_LIBS) \
  $(GPM_LIBS) \
  $(UTIL_LIBS) \
  $(EXECINFO_LIBS) \
  $(PTHREAD_LIBS) \
  $(LIBM) \
  $(LIBICONV) \
  -lz

# --- Native Wayland backend (optional, --with-wayland) ---
# The xdg-shell protocol glue is generated at build time from the system
# wayland-protocols XML by wayland-scanner: the client header must exist before
# any .c that includes it is compiled (BUILT_SOURCES), and the generated .c is a
# nodist source (regenerated locally, never shipped in the dist tarball).
# we_wayland.c / we_render_wayland.c are listed in we_SOURCES under the
# conditional, so automake still distributes them when the backend is off.
if HAVE_WAYLAND
we_SOURCES += $(WAYLAND_SOURCES)
nodist_we_SOURCES = xdg-shell-protocol.c primary-selection-unstable-v1-protocol.c \
  xdg-decoration-unstable-v1-protocol.c
BUILT_SOURCES = xdg-shell-client-protocol.h \
  primary-selection-unstable-v1-client-protocol.h \
  xdg-decoration-unstable-v1-client-protocol.h
CLEANFILES = xdg-shell-client-protocol.h xdg-shell-protocol.c \
  primary-selection-unstable-v1-client-protocol.h \
  primary-selection-unstable-v1-protocol.c \
  xdg-decoration-unstable-v1-client-protocol.h \
  xdg-decoration-unstable-v1-protocol.c
AM_CFLAGS += $(WAYLAND_CFLAGS)
we_LDADD += $(WAYLAND_LIBS)

xdg-shell-client-protocol.h:
	$(WAYLAND_SCANNER) client-header \
	  $(WAYLAND_PROTOCOLS_DIR)/stable/xdg-shell/xdg-shell.xml $@
xdg-shell-protocol.c:
	$(WAYLAND_SCANNER) private-code \
	  $(WAYLAND_PROTOCOLS_DIR)/stable/xdg-shell/xdg-shell.xml $@

# Primary selection (middle-click paste): xwpe owns PRIMARY as well as CLIPBOARD,
# matching the X11 backend.  Same wayland-scanner generation as xdg-shell.
primary-selection-unstable-v1-client-protocol.h:
	$(WAYLAND_SCANNER) client-header \
	  $(WAYLAND_PROTOCOLS_DIR)/unstable/primary-selection/primary-selection-unstable-v1.xml $@
primary-selection-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code \
	  $(WAYLAND_PROTOCOLS_DIR)/unstable/primary-selection/primary-selection-unstable-v1.xml $@

# Server-side decorations (title bar + resize borders): xwpe asks the compositor
# to draw the window frame via xdg-decoration.  Same wayland-scanner generation.
xdg-decoration-unstable-v1-client-protocol.h:
	$(WAYLAND_SCANNER) client-header \
	  $(WAYLAND_PROTOCOLS_DIR)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml $@
xdg-decoration-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code \
	  $(WAYLAND_PROTOCOLS_DIR)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml $@

# BUILT_SOURCES only fires for the default `all` target; this explicit
# dependency guarantees the generated client headers exist before we_wayland.c
# is compiled even for `make we` or a parallel `make -j`.
we_wayland.$(OBJEXT) we_wlframe.$(OBJEXT) we_render_wayland.$(OBJEXT): \
  xdg-shell-client-protocol.h \
  primary-selection-unstable-v1-client-protocol.h \
  xdg-decoration-unstable-v1-client-protocol.h
endif

# --- AI assistant (optional, --enable-ai) ---
# Grafted onto the fd-loop + LSP spine (Ollama / OpenAI-compatible / Claude).
# Listed under the conditional so automake still ships the sources in the dist
# tarball when AI is off, exactly like the Wayland backend above.  json-c is
# already linked; the plain-HTTP backends (Ollama, localhost OpenAI-compatible)
# need no extra library.  TLS libs are pulled in only under --enable-ai-tls.
if WPE_AI
we_SOURCES += $(AI_SOURCES)
# The first process of an assistant command's sandbox (we_contain.c starts it
# through bwrap): installed beside the editor's other helpers, and found beside
# the editor itself in a build tree.
pkglibexec_PROGRAMS = xwpe-contain
# Its command line for the evaluation lanes (we_contain_face.c) holds a program by
# the same owner as the editor's own commands, so it links that owner.
xwpe_contain_SOURCES = xwpe-contain.c we_contain_lock.c we_contain_lock.h we_contain_proto.h \
  we_contain_face.c we_contain_face.h we_contain_face_hooks.c we_contain.c we_contain_hold.c we_netroutes.c we_ai_egress.c we_treedrop.c we_gitscan.c we_githolder.c we_homehold.c we_gitwatch.c \
  we_journal.c we_procid.c we_ai_ownnames.c we_ai_path.c we_gitfacts.c we_runmark.c we_runhash.c we_write.c we_fileop.c we_winkind.c \
  we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_testseam.c \
  xwpe-keep.c xwpe-sweep.c we_ai_gone.c we_gitfront.c we_gitfront.h we_gitcopy.c we_gitcopy.h we_gitacts.c we_gitdoor.c
xwpe_contain_CFLAGS = $(AM_CFLAGS) $(SECCOMP_CFLAGS) -DWPE_CONTAIN_FACE
xwpe_contain_LDADD = $(SECCOMP_LIBS) $(UTIL_LIBS) $(PTHREAD_LIBS)
if WPE_AI_TLS
AM_CFLAGS += $(AITLS_CFLAGS)
we_LDADD += $(AITLS_LIBS)
endif
if WPE_AI_AGENT_HOST
we_SOURCES += $(AI_HOST_SOURCES)
endif
endif

# --- Header files (for dist) ---
noinst_HEADERS = \
  we_features.h \
  Xwpe.h \
  WeString.h \
  WeXterm.h \
  we_xbackbuf.h \
  we_xim.h \
  WeProg.h \
  WeExpArr.h \
  we_debpath.h \
  we_javasrc.h \
  we_a68src.h \
  we_debsess.h \
  we_builtlines.h \
  we_debreq.h \
  we_debkeys.h \
  we_gdbmi.h \
  we_menurows.h \
  we_menus.h \
  we_commands.h \
  we_mousedrain.h \
  we_termrelease.h \
  we_crash_say.h \
  we_thread.h \
  we_keymap.h \
  we_keydec.h \
  we_codeset.h \
  we_keycode.h \
  we_bindings.h \
  we_bars.h \
  we_render.h \
  we_render_glyphs.h \
  we_thumb.h \
  we_page.h \
  we_palette.h \
  we_childsig.h \
  we_platform.h \
  we_child.h \
  we_contain.h \
  we_gitscan.h \
  we_gitacts.h \
  we_gitdoor.h \
  we_githolder.h \
  we_gitlock.h \
  we_gitserve.h \
  we_gitset.h \
  we_homehold.h \
  we_gitwatch.h \
  we_journal.h \
  we_procid.h \
  we_gitfacts.h \
  we_ai_taint.h \
  we_runmark.h \
  we_runhash.h \
  we_contain_proto.h \
  we_pin.h \
  we_contain_hold.h \
  we_contain_lock.h \
  we_headers.h \
  we_startcmd.h \
  we_startplan.h \
  we_gdbtrust.h \
  we_path.h \
  we_places.h \
  we_endwork.h \
  we_rundir.h \
  we_treedrop.h \
  we_ai_session.h \
  we_ai_record.h \
  we_seen.h \
  we_read.h \
  we_number.h \
  we_progname.h \
  we_listsel.h \
  we_listorder.h \
  we_helpbuf.h \
  we_fmt.h \
  we_traceline.h \
  we_fit.h \
  we_shown.h \
  we_fieldview.h \
  we_netroutes.h \
  we_numtext.h \
  we_errpat.h \
  we_optval.h \
  we_optline.h \
  we_optkeys.h \
  we_fieldtake.h \
  we_manpat.h \
  we_wayland.h \
  we_wlframe.h \
  we_wlsock.h \
  we_wlkeys.h \
  we_wlim.h \
  we_wlaxis.h \
  we_chrome.h \
  we_fdloop.h \
  we_sessend.h \
  we_click.h \
  we_rowkey.h \
  we_hold.h \
  we_paint.h \
  we_layout.h \
  we_grid.h \
  we_testseam.h \
  we_testdump.h \
  we_buffer.h \
  we_waitline.h \
  we_progrow.h \
  we_outtrim.h \
  we_winkind.h \
  we_sanitize.h \
  we_synrow.h \
  we_cancel.h \
  we_pmsg.h \
  we_closed.h \
  we_lineend.h \
  we_write.h \
  we_far.h \
  we_walk.h \
  we_fileop.h \
  we_rowfind.h \
  we_rowfind_dialect.h \
  we_rowfind_fold.h \
  we_compose.h \
  we_rowread.h \
  we_symbols.h \
  we_symwin.h \
  we_utf8.h \
  we_trace.h \
  we_vterm.h \
  we_dap_proto.h \
  we_dap.h \
  we_bsp.h \
  we_lsp.h \
  we_lsp_pos.h \
  we_ai.h \
  we_ai_ckrec.h \
  we_ai_ckfolder.h \
  we_ai_kept.h \
  we_ai_bits.h \
  we_ai_ways.h \
  we_ai_lines.h \
  we_ai_rest.h \
  we_ai_pace.h \
  we_ai_openrun.h \
  we_ai_gone.h \
  we_askkey.h \
  we_asktext.h \
  we_ai_opgen.h \
  we_ai_ownnames.h \
  we_ai_instr.h \
  we_ai_step.h \
  we_ai_budget.h \
  we_ai_usage.h \
  we_ai_conn.h \
  we_ai_loop.h \
  we_ai_live.h \
  we_ai_toolcall.h \
  we_ai_toolwire.h \
  we_ai_toolread.h \
  we_ai_path.h \
  we_ai_box.h \
  we_ai_wait.h \
  we_ai_http.h \
  we_ai_egress.h \
  we_ai_authority.h \
  we_ai_http_sync.h \
  we_ai_host.h \
  we_ai_hostinit.h \
  we_clip.h \
  attrb.h \
  edit.h \
  keys.h \
  makro.h \
  messages.h \
  model.h \
  options.h \
  progr.h \
  unixkeys.h \
  unixmakr.h

# --- Build-tree symlinks so ./wpe (and ./xwpe, ./xwe) work WITHOUT installing.
#     The mode is chosen by argv[0] basename: run as ./wpe and the programming
#     layer (Alt-Q LSP, F9 compile, debugger) is on; ./we is the plain editor.
#     Mirrors the install-exec-hook below, but in the build dir. ---
all-local: we$(EXEEXT)
	rm -f wpe$(EXEEXT) && $(LN_S) we$(EXEEXT) wpe$(EXEEXT)
if HAVE_X11
	rm -f xwpe$(EXEEXT) xwe$(EXEEXT) && \
	  $(LN_S) we$(EXEEXT) xwpe$(EXEEXT) && \
	  $(LN_S) we$(EXEEXT) xwe$(EXEEXT)
endif

clean-local:
	rm -f wpe$(EXEEXT) xwpe$(EXEEXT) xwe$(EXEEXT)
	rm -rf tests/.strip-cache

# --- Symlinks: wpe, xwpe, xwe -> we ---
install-exec-hook:
	cd $(DESTDIR)$(bindir) && \
	  rm -f wpe && \
	  $(LN_S) we wpe
if HAVE_X11
	cd $(DESTDIR)$(bindir) && \
	  rm -f xwpe xwe && \
	  $(LN_S) we xwpe && \
	  $(LN_S) we xwe
endif

uninstall-hook:
	rm -f $(DESTDIR)$(bindir)/wpe
if HAVE_X11
	rm -f $(DESTDIR)$(bindir)/xwpe \
	      $(DESTDIR)$(bindir)/xwe
endif

# --- Library/data files ---
xwpedatadir = $(pkglibdir)
xwpedata_DATA = syntax_def

# Help files need renaming on install
hicoloricondir = $(datadir)/icons/hicolor

install-data-local:
	$(MKDIR_P) $(DESTDIR)$(xwpedatadir)
	$(INSTALL_DATA) $(srcdir)/help.xwpe_eng $(DESTDIR)$(xwpedatadir)/help.xwpe
	$(INSTALL_DATA) $(srcdir)/help.key_eng $(DESTDIR)$(xwpedatadir)/help.key
	$(MKDIR_P) $(DESTDIR)$(hicoloricondir)/scalable/apps
	$(INSTALL_DATA) $(srcdir)/icons/xwpe.svg \
		$(DESTDIR)$(hicoloricondir)/scalable/apps/xwpe.svg
	@if command -v rsvg-convert >/dev/null 2>&1; then \
		for s in 256 128 64 48; do \
			$(MKDIR_P) $(DESTDIR)$(hicoloricondir)/$${s}x$${s}/apps; \
			rsvg-convert -w $$s -h $$s $(srcdir)/icons/xwpe.svg \
				-o $(DESTDIR)$(hicoloricondir)/$${s}x$${s}/apps/xwpe.png; \
		done; \
		for s in 32 24 16; do \
			$(MKDIR_P) $(DESTDIR)$(hicoloricondir)/$${s}x$${s}/apps; \
			rsvg-convert -w $$s -h $$s $(srcdir)/icons/xwpe-small.svg \
				-o $(DESTDIR)$(hicoloricondir)/$${s}x$${s}/apps/xwpe.png; \
		done; \
	else \
		echo "rsvg-convert not found; only scalable SVG installed"; \
	fi

uninstall-local:
	rm -f $(DESTDIR)$(xwpedatadir)/help.xwpe \
	      $(DESTDIR)$(xwpedatadir)/help.key \
	      $(DESTDIR)$(hicoloricondir)/scalable/apps/xwpe.svg
	@for s in 256 128 64 48 32 24 16; do \
		rm -f $(DESTDIR)$(hicoloricondir)/$${s}x$${s}/apps/xwpe.png; \
	done

# --- Man pages ---
# xwpe.1 is the real page; we.1/wpe.1/xwe.1 are ".so man1/xwpe.1" redirects.
dist_man1_MANS = we.1 wpe.1 xwe.1 xwpe.1

# --- Desktop file + AppStream MetaInfo ---
desktopdir = $(datadir)/applications
desktop_DATA = xwpe.desktop
metainfodir = $(datadir)/metainfo
metainfo_DATA = io.codeberg.mendezr.xwpe.metainfo.xml

# --- Unit tests ---
check_PROGRAMS = test_synrow test_syntax_counts test_brkmatch test_lsp_positions test_checkheader test_fl_sel_len test_syntax_def test_fdloop test_clipboard test_lsp_doctor test_lsp_semantic test_lsp_truecolor test_dap test_dap_dlv test_dap_gdb test_dap_lldb test_dap_scala test_bsp_close test_lsp_requests test_lsp_scala test_lsp_clangd test_lsp_python test_lsp_gopls test_lsp_rust test_debpath test_debsess test_debreq test_debkeys test_gdbmi test_menurows test_mousedrain test_termrelease test_child test_childsig test_childfds test_childfds_loop test_childsafe test_keymap test_keyspace test_keydec test_codeset test_bindings test_menus test_commands test_paint test_paint_loop test_splice test_lineend test_write_owner test_fileop edit_driver test_startcmd test_startplan test_gdbtrust test_path test_path_say test_progname test_fieldtake test_layout test_rowfind test_rowfind_nojit test_rowfind_utfcheck test_rowfind_split test_rowfind_bound test_rowfind_fold test_rowfind_dialect test_listsel test_listorder test_helpbuf test_number_parse test_errpat test_optval test_optline test_fmt test_numtext test_winkind test_winkind_open test_symbols test_crash_say test_work

# The owner of a formatted text written into storage (we_fmt.c): a number is
# shown in full or refused, a command or a path is never written cut, a
# sentence that does not fit is cut at a character and ends in "...", a
# request built in blocks never carries a mark.  Every storage has guard
# bytes after it, so a byte written past the size fails in a plain build.
# The heap limit is lowered so its refusal can be reached.
test_fmt_SOURCES = tests/test_fmt.c we_fmt.c
test_fmt_CFLAGS = $(TEST_CFLAGS) -DWPE_FMT_HEAP_LIMIT=1000

# The line:column of a window's frame and the counts of a replace
# (we_numtext.h): shown in full at any size, or refused, never written past
# the caller's storage.
test_numtext_SOURCES = tests/test_numtext.c we_fmt.c
test_numtext_CFLAGS = $(TEST_CFLAGS)

# The owner of the selected entry of a list window (we_listsel.c): a
# selection names an entry or nothing, the blank row that ends a project
# list is never an entry, Delete cannot remove it, and the directory tree
# names no subdirectory for an ancestor row.
test_listsel_SOURCES = tests/test_listsel.c we_listsel.c
test_listsel_CFLAGS = $(TEST_CFLAGS)

# The owner of the order of a File Manager list (we_listorder.c): 50,000
# names cost under n times 20 comparisons (a count, not a time), and the
# order is the one-by-one insertion's, equal keys in the order the folder
# gave them, by name and by time or size.
test_listorder_SOURCES = tests/test_listorder.c we_listorder.c
test_listorder_CFLAGS = $(TEST_CFLAGS)

# The owner of "which kind of window is this, and what does it hold"
# (we_winkind.c): each kind answers only for its own payload, a window the
# editor opened itself is known by the intent that opened it and not by its
# title, a command asked of a window without text is refused naming the
# command, and a close leaves nothing behind.
test_winkind_SOURCES = tests/test_winkind.c we_winkind.c tests/stub_write_window.c
test_winkind_CFLAGS = $(TEST_CFLAGS)

# The one finder of windows (we_winkind.c, e_window_find): for every kind of
# window and every desk of the table, a request for the editor's own window is
# never answered by a file of the user's, and a request for a file never by one
# of the editor's own windows, the clipboard or a list; a label is kept whole.
test_winkind_open_SOURCES = tests/test_winkind_open.c we_winkind.c tests/stub_write_window.c
test_winkind_open_CFLAGS = $(TEST_CFLAGS)

# The poison on a window that ended (we_winkind.c): a sanitizer build reports
# a read of a window the user closed until the editor's loop frees it, and
# does not report the one question that is always legal, whether it is still
# open.  Built with -fsanitize=address where the compiler has it.
if HAVE_ASAN_UNITS
check_PROGRAMS += test_winlife_poison
test_winlife_poison_SOURCES = tests/test_winlife_poison.c we_winkind.c tests/stub_write_window.c
test_winlife_poison_CFLAGS = $(TEST_CFLAGS) -fsanitize=address -fno-omit-frame-pointer
test_winlife_poison_LDFLAGS = -fsanitize=address
# The step this system needs after the link before a sanitizer program runs
# (configure's ASAN_UNIT_RUN_PREP: paxctl +a on NetBSD, elfctl -e +noaslr on
# FreeBSD, ":" elsewhere).  The
# objects and libraries are appended to this command, so the step runs from a
# shell around the whole link.
test_winlife_poison_LINK = $(SHELL) -c '"$$@" && $(ASAN_UNIT_RUN_PREP) $@' sanitizer-link \
  $(CCLD) $(test_winlife_poison_CFLAGS) $(CFLAGS) $(test_winlife_poison_LDFLAGS) $(LDFLAGS) -o $@
endif

# The owner of a help or Info token taken into storage (we_helpbuf.c): a
# token is written whole or cut at a character, never past its buffer, and
# a mark that does not fit is refused.
test_helpbuf_SOURCES = tests/test_helpbuf.c we_helpbuf.c
test_helpbuf_CFLAGS = $(TEST_CFLAGS)

# The bracket matcher (we_brkmatch.c): golden text of where Matching BracKet
# lands over each pair, quoted text, comments, a // tail and an #else side, so
# splitting the matcher into steps cannot move the cursor to another bracket.
test_brkmatch_SOURCES = tests/test_brkmatch.c we_brkmatch.c
test_brkmatch_CFLAGS = $(TEST_CFLAGS)

# The lines of the text a program was built from (we_builtlines.c): after
# edits, Undo, a block moved and a file read again, a built line is found on
# its own text or nowhere, against a plain model over random edits.
check_PROGRAMS += test_built_lines_unit
test_built_lines_unit_SOURCES = tests/test_built_lines_unit.c we_builtlines.c we_builtlines.h
test_built_lines_unit_CFLAGS = $(TEST_CFLAGS)

# The readers of a row (we_rowread.h): what a walk gets for a row the text
# does not have, the byte before a row and the bytes past its NUL, in a
# hostile frame that makes a read outside the text change the answer in a
# plain build too.  The unit needs edit.h and the header, no object.
check_PROGRAMS += test_thumb
test_thumb_SOURCES = tests/test_thumb.c we_thumb.h
test_thumb_CFLAGS = $(TEST_CFLAGS)

# Where the view goes on PgUp and PgDn (we_page.h): a page step keeps the
# row at the edge and never passes over a line.  The header alone, no object.
check_PROGRAMS += test_page
test_page_SOURCES = tests/test_page.c we_page.h
test_page_CFLAGS = $(TEST_CFLAGS)

# When two presses are one double click (we_click.h): the two clocks, the
# server's 32-bit wrap, and a press that was waiting.  The header alone.
check_PROGRAMS += test_click_time
test_click_time_SOURCES = tests/test_click_time.c we_click.h
test_click_time_CFLAGS = $(TEST_CFLAGS)

check_PROGRAMS += test_rowread
test_rowread_SOURCES = tests/test_rowread.c we_rowread.h
test_rowread_CFLAGS = $(TEST_CFLAGS)

# The owner of a compiler's message pattern (we_errpat.c): a pattern is read
# once into rows and warning tests, a text cut inside a token is refused with
# a reason, a surprising reading is noted, and no byte outside the text is
# read, whatever the text.
test_errpat_SOURCES = tests/test_errpat.c we_errpat.c we_fmt.c
test_errpat_CFLAGS = $(TEST_CFLAGS)

# The owner of an option value's stored form (we_optval.c): a value reads
# back byte for byte, whatever it holds, and no byte outside the value or
# the buffer is touched.
test_optval_SOURCES = tests/test_optval.c we_optval.c
test_optval_CFLAGS = $(TEST_CFLAGS)

# The owner of a text value written as a line of a settings file
# (we_optline.c): a value with a control byte is never written as a line, a
# '|' never shifts the fields of a joined value, and the file keeps the
# setting's earlier value.
test_optline_SOURCES = tests/test_optline.c we_optline.c
test_optline_CFLAGS = $(TEST_CFLAGS)

# Names the signals it ignores; the pyte rows run it as a program the editor
# started.  Built by `make check`, not run by it.
check_PROGRAMS += sigstate
sigstate_SOURCES = tests/sigstate.c
sigstate_CFLAGS = $(TEST_CFLAGS)

# Holds a state the rows know before they ask: descriptors of every kind, two
# named threads with a signal mask each, one ignored and one caught signal, its
# own session and working folder.  It prints what it holds and waits for its
# input to close, so a row can ask the owner of the process table about the same
# pid and compare.  Built by `make check`, not run by it; tests/procinfo-record.sh
# runs it under each system's own tools.
check_PROGRAMS += procwitness
procwitness_SOURCES = tests/procwitness.c
procwitness_CFLAGS = $(TEST_CFLAGS)
procwitness_LDADD = $(PTHREAD_LIBS)

# The owner of how long a path the editor holds may be (we_path.c): copy,
# join and cat that refuse instead of cutting, at the boundary of a buffer.
test_path_SOURCES = tests/test_path.c we_path.c we_fmt.c
test_path_CFLAGS = $(TEST_CFLAGS)

# The sentence a refused path gets (we_path.h), checked against a system whose
# PATH_MAX is 1024 and NAME_MAX 255: the number is the system's, not the
# editor's room.  Its own program, because test_path.c reads the real PATH_MAX.
test_path_say_SOURCES = tests/test_path_say.c we_path.c we_fmt.c
test_path_say_CFLAGS = $(TEST_CFLAGS)

# The owner of the name of what a build makes from a source (we_progname.c):
# the extension and stem of a name, the program, the object and the debug
# binary under Exedir through the start plan's operand, a result that does
# not fit refused whole, and the project's two names.
test_progname_SOURCES = tests/test_progname.c we_testseam.c we_progname.c we_path.c we_places.c we_read.c we_seen.c we_startplan.c we_startcmd.c we_child.c we_procid.c we_fdloop.c we_debreq.c we_fmt.c
test_progname_CFLAGS = $(TEST_CFLAGS)
test_progname_LDADD = $(UTIL_LIBS)

# The owner of a number the user or a file gives the editor (we_number.c):
# the parser reads a text whole and refuses overflow and trailing text, the
# range of each kind, and the field's accept (saturating Go to Line).  Links
# the editor's string helpers only; the status row is a stub of the test.
test_number_parse_SOURCES = tests/test_number_parse.c we_number.c WeString.c we_fmt.c
test_number_parse_CFLAGS = $(AM_CFLAGS)

# The owner of the copy out of a dialog field (we_fieldtake.h): a text that
# does not fit its destination is refused, never written past it.
test_fieldtake_SOURCES = tests/test_fieldtake.c
test_fieldtake_CFLAGS = $(TEST_CFLAGS)

# Where the editor's temporary folder goes ($TMPDIR when usable and safe, else
# /tmp) and how it is made and named: the owner's rows, the editor's trace and
# the debug folders' owner played by stand-ins.
check_PROGRAMS += test_rundir
test_rundir_SOURCES = tests/test_rundir.c tests/test_pathlimit.h we_testseam.c we_rundir.c we_treedrop.c we_journal.c we_procid.c we_child.c we_fdloop.c we_write.c we_seen.c we_winkind.c we_places.c we_path.c we_fmt.c we_runhash.c we_read.c
test_rundir_CFLAGS = $(TEST_CFLAGS)
test_rundir_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_rundir_LDADD = $(UTIL_LIBS)

# The walk that removes a folder of the editor's own with the folders a
# command left unreadable (we_treedrop.c): the owner's rows, path owner only.
# Must also run on the BSD VMs and the macOS mirror before the pass closes.
check_PROGRAMS += test_treedrop
test_treedrop_SOURCES = tests/test_treedrop.c tests/interpose.h we_testseam.c we_treedrop.c we_path.c we_fmt.c
test_treedrop_CFLAGS = $(TEST_CFLAGS)
test_treedrop_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The pattern Function Index looks for in every MANPATH folder
# (we_manpat.h): built through the path owner, whole or refused.
check_PROGRAMS += test_manpat
test_manpat_SOURCES = tests/test_manpat.c we_path.c we_fmt.c
test_manpat_CFLAGS = $(TEST_CFLAGS)

# The owner of the start plan: we_startplan.c with the store (we_startcmd.c)
# and the children's owner it starts through.  The operand rule on every
# role, a folder value refused as an option, links followed out of the
# folder, a removal outside dropped and a write outside asked, the home
# folder never a root, a plan equal in effect to the user's own, one
# record per plan, the cover check of a step, and mutants of the rules.
test_startplan_SOURCES = tests/test_startplan.c we_testseam.c tests/test_pathlimit.h tests/macho_real.h we_places.c we_path.c we_read.c we_seen.c we_startplan.c we_startcmd.c we_child.c we_procid.c we_fdloop.c we_debreq.c we_fmt.c
test_startplan_CFLAGS = $(TEST_CFLAGS)
# The judge of the user's own gdb safe-path (we_gdbtrust.c), with the plan's
# owner it answers to: what reaches the project, what others can write.
test_gdbtrust_SOURCES = tests/test_gdbtrust.c we_testseam.c we_gdbtrust.c we_places.c we_path.c we_read.c we_seen.c we_startplan.c we_startcmd.c we_child.c we_procid.c we_fdloop.c we_debreq.c we_fmt.c
test_gdbtrust_CFLAGS = $(TEST_CFLAGS)
test_gdbtrust_LDADD = $(UTIL_LIBS)
# The rows that make an allocation fail take over malloc and realloc, which
# needs a linker with --wrap.  Without one (Apple's ld) the test is built
# without them and reports those rows as SKIP.
if HAVE_LD_WRAP
test_startplan_CFLAGS += -DWPE_TEST_LD_WRAP=1
test_startplan_LDFLAGS = -Wl,--wrap=malloc -Wl,--wrap=realloc -Wl,--wrap=realpath -Wl,--wrap=lstat
endif
test_startplan_LDADD = $(UTIL_LIBS)

# The owner of the question about a folder's commands: we_startcmd.c alone.
# The store's round trip (escapes, a changed command, one record per folder
# and key, the cap), every way a store fails closed (missing, another
# version, a bad line, a link), folders through a link, the user's own and
# the built-in texts, and the printable form of a command.
test_startcmd_SOURCES = tests/test_startcmd.c tests/seam_arm.h we_testseam.c tests/test_pathlimit.h we_startcmd.c we_shown.h we_places.c we_path.c we_read.c we_seen.c we_fmt.c
test_startcmd_CFLAGS = $(TEST_CFLAGS)

# The text's owner: we_buffer.c alone (the editor's side of its seam is
# stubbed by the test).  Marks and breakpoints move with their lines, Undo
# and Redo give back exactly the text in one key per action, a refused
# allocation changes nothing, a view keeps no undo.
test_splice_SOURCES = tests/test_splice.c we_buffer.c we_testseam.c we_fmt.c we_winkind.c tests/stub_write_window.c
test_splice_CFLAGS = $(TEST_CFLAGS)

# The owner of a file's line endings: we_lineend.c on the buffer's owner.
# A file's bytes become rows and rows become bytes, in both styles, and
# what the buffer made goes back into it as it was.
test_lineend_SOURCES = tests/test_lineend.c we_buffer.c we_testseam.c we_fmt.c we_lineend.c we_winkind.c tests/stub_write_window.c
test_lineend_CFLAGS = $(TEST_CFLAGS)

# The owner of the waiting lines at the foot of Messages (we_waitline.c) on
# the buffer's owner, the editor's side played by stubs: lines in the order
# Esc ends them, output above the foot, a clear that keeps the lines, a row
# the user rewrote left alone.
check_PROGRAMS += test_waitline
test_waitline_SOURCES = tests/test_waitline.c we_waitline.c we_progrow.c we_buffer.c we_testseam.c we_lineend.c we_winkind.c we_fmt.c tests/stub_write_window.c
test_waitline_CFLAGS = $(TEST_CFLAGS)

# The owner of the program's unfinished line in Messages (we_progrow.c) with
# the waiting lines' owner and the buffer's owner, the editor's side played by
# stubs: a half line continued across reads, another writer's line above it,
# a clear, a wrap, a backspace over a whole character.
check_PROGRAMS += test_progrow
test_progrow_SOURCES = tests/test_progrow.c we_progrow.c we_waitline.c we_buffer.c we_testseam.c we_lineend.c we_winkind.c we_fmt.c tests/stub_write_window.c
test_progrow_CFLAGS = $(TEST_CFLAGS)

# The lines kept behind a box until it closes (we_pmsg.c), the editor's side
# played by recorders: the order they come out in, the count of the ones
# that did not fit, and a checklist drawn twice behind one box coming out once.
check_PROGRAMS += test_pmsg
test_pmsg_SOURCES = tests/test_pmsg.c we_pmsg.c we_fmt.c
test_pmsg_CFLAGS = $(TEST_CFLAGS)

# The owner of writing the user's text (we_write.c), the editor's side
# played by stubs: the one sentence a failed write says, the backup copy
# (private, counted as made only when whole), the restore after a write
# that fails half way (by rename, through a link, with a hard link, one that
# fails), the size limit as an outcome and SIGXFSZ put back.
test_write_owner_SOURCES = tests/test_write_owner.c tests/seam_arm.h we_testseam.c tests/seen_rows.h tests/testdir.h we_write.c we_places.c we_path.c we_seen.c we_fmt.c we_winkind.c we_runhash.c we_read.c
test_write_owner_CFLAGS = $(TEST_CFLAGS)
test_write_owner_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The owner of copying, moving, linking and removing the user's files
# (we_fileop.c) over the write owner's bytes, the editor's side played by
# stubs: the atom (a copy is new, private, whole or absent, and one rename
# puts it in place), the name that is not replaced, the sentence per step,
# the wastebasket.
test_fileop_SOURCES = tests/test_fileop.c tests/seam_arm.h we_testseam.c we_fileop.c we_write.c we_path.c we_places.c we_read.c we_seen.c we_fmt.c we_winkind.c we_runhash.c
test_fileop_CFLAGS = $(TEST_CFLAGS)
test_fileop_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The owner of the work that is pending when the editor ends (we_endwork.c):
# the registry and its order, the one question's lines, buttons and default,
# what the answer settles and keeps, and the note of an end nobody was asked
# about (private, replaced whole, never written through a link, judged before
# it is shown).  The box, the voice and the trace are the owner's hooks, so
# this row links no screen.
check_PROGRAMS += test_endwork
test_endwork_SOURCES = tests/test_endwork.c tests/testdir.h tests/seam_arm.h we_testseam.c we_endwork.c we_endwork.h we_write.c we_places.c we_path.c we_seen.c we_fmt.c we_winkind.c we_runhash.c we_read.c we_fit.c
test_endwork_CFLAGS = $(TEST_CFLAGS)

# The one place a C test makes its folder and states what it assumes about
# the user running it (tests/testdir.h): the folder is in a group of the
# user's, a mode is read back, a premise that does not hold is a SKIP by name
# or, in an unprivileged run, a counted FAIL.  The refusals of a BSD are made
# on any system by the fake chown and fchmod (tests/fakechmod.h).
# tests/check-mode-premise.sh fails a test that sets a special-bit mode
# without it.
check_PROGRAMS += test_testdir
test_testdir_SOURCES = tests/test_testdir.c tests/testdir.h tests/fakechmod.h
test_testdir_CFLAGS = $(TEST_CFLAGS)
test_testdir_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The one resolver of "the C library's function behind a test's hook"
# (tests/interpose.h): a hook is found under the name the compiler bound it
# to, so a system that renames a function (NetBSD's fstat is __fstat50) cannot
# send the hook back to itself.  The program hooks fstat, calls it once and
# proves the library's answer came back, and that a hook the library's
# function leads back into ends the program with its name.  Every hooking
# program links with TEST_EXPORT_DYNAMIC, which configure measures.
# tests/check-interpose.sh fails a test that looks a function up by its C
# spelling anywhere else.
check_PROGRAMS += test_interpose
test_interpose_SOURCES = tests/test_interpose.c tests/interpose.h tests/linebuf.h
test_interpose_CFLAGS = $(TEST_CFLAGS)
test_interpose_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The owner of "is this the object I saw" (we_seen.c): the judge's table
# built by hand, the held folder, and the rows that need a file system that
# gives an inode number back.  Those rows run on a disk file system (the
# build tree, or XWPE_TEST_REUSE_DIR) and print which one; on one that never
# gives a number back they say SKIP and why.
check_PROGRAMS += test_seen
test_seen_SOURCES = tests/test_seen.c tests/seam_arm.h we_testseam.c tests/seen_rows.h tests/testdir.h we_seen.c we_fmt.c
test_seen_CFLAGS = $(TEST_CFLAGS)
test_seen_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The same owner where the table of mounts is a list, as on the BSDs and
# macOS: the table is the test's own (tests/mount_shim.h), played where
# getmntent writes it.
if HAVE_MNTENT
check_PROGRAMS += test_seen_list
test_seen_list_SOURCES = tests/test_seen_list.c tests/interpose.h tests/linebuf.h tests/mount_shim.h we_testseam.c we_seen.c we_fmt.c
test_seen_list_CFLAGS = $(TEST_CFLAGS) -I$(srcdir)/tests -DWPE_PLATFORM_MOUNT_SHIM='"mount_shim.h"'
test_seen_list_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# A walk on such a system, with a dead mount in the table and one it misses.
check_PROGRAMS += test_walk_list
test_walk_list_SOURCES = tests/test_walk_list.c tests/test_watchdog.h tests/interpose.h tests/linebuf.h tests/mount_shim.h we_walk.c we_far.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_walk_list_CFLAGS = $(TEST_CFLAGS) -I$(srcdir)/tests -DWPE_PLATFORM_MOUNT_SHIM='"mount_shim.h"'
test_walk_list_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_walk_list_LDADD = $(UTIL_LIBS)
endif

# The owner of "a file is read by a name the editor did not choose"
# (we_read.c): every kind of object under a name, with the link policy, the
# four faces and the three bounds, against a reference function that says
# what each cell must give, plus the identity, the memory stream and the
# folder face.  The open is hooked, so a row can say a device was never
# opened.
check_PROGRAMS += test_read_owner
test_read_owner_SOURCES = tests/test_read_owner.c tests/seam_arm.h we_testseam.c tests/testdir.h we_read.c we_seen.c we_path.c we_fmt.c
test_read_owner_CFLAGS = $(TEST_CFLAGS)
test_read_owner_LDFLAGS = $(TEST_EXPORT_DYNAMIC)

# The same owner behind a line protocol, for the edit model's walks
# (tests/edit_model/cdriver.py).  Built by `make check`, not run by it.
edit_driver_SOURCES = tests/edit_driver.c we_buffer.c we_testseam.c we_fmt.c we_winkind.c tests/stub_write_window.c
edit_driver_CFLAGS = $(TEST_CFLAGS)

# The screen's owner: we_paint.c with the fd loop only (the desk is given
# through hooks the test sets).  A paint asked for under a box waits, the
# same paint is kept once, the queue is bounded and says what it refused,
# paints run in the order asked, one that opens a box leaves the rest for
# later, a box inside a box keeps the screen, and nothing runs on leave.
test_paint_SOURCES = tests/test_paint.c we_paint.c we_fdloop.c we_grid.c we_testseam.c we_fmt.c we_traceline.c
test_paint_CFLAGS = $(TEST_CFLAGS)

# The loops that own the screen without a box: a noted size is taken and told
# to the loop, a wait after a command reads again after a resize, a loop that
# reads around the owner is traced, and a box inside a loop is not flagged.
test_paint_loop_SOURCES = tests/test_paint_loop.c we_paint.c we_fdloop.c we_grid.c we_testseam.c we_fmt.c we_traceline.c
test_paint_loop_CFLAGS = $(TEST_CFLAGS)

# The box layout owner: we_layout.c with the screen's owner and the fd loop
# only (the desk is given through hooks the test sets).  Where each rule puts
# a box at the displays' sizes, the stack the walk lays out outermost first,
# and the stamp that keeps a background saved at another size from being put
# back.
test_layout_SOURCES = tests/test_layout.c we_layout.c we_paint.c we_fdloop.c we_grid.c we_testseam.c we_fmt.c we_traceline.c
test_layout_CFLAGS = $(TEST_CFLAGS)

# The expanding array: a size that does not fit is refused, not wrapped, and
# growth keeps every element.
check_PROGRAMS += test_exparr
test_exparr_SOURCES = tests/test_exparr.c WeExpArr.c
test_exparr_CFLAGS = $(TEST_CFLAGS)

# The owner of a search over a row: we_rowfind.c with the dialect it says the
# Find text in, linked with PCRE2.  A differential against PCRE2 run by hand
# on every start of a row, the invariants of every hit, the progress of
# Search Again and Change All on rows wrapped at a chosen width, the bound on
# work and memory with the numbers it counts, and the speed bounds.  Built
# four times from one source: this one on the JIT where the library has it;
# the nojit build on the interpreter, whose digest and counts must equal this
# one's; the utfcheck build, where the engine's own check of the text it is
# given is never skipped and any complaint fails; and the split build, which
# forces the two-bracket spelling a library older than 10.48 needs.
ROWFIND_TEST_HOOKS = -DWPE_ROWFIND_TEST_HOOKS
test_rowfind_SOURCES = tests/test_rowfind.c we_rowfind.c we_rowfind_dialect.c we_fmt.c
test_rowfind_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_LDADD = $(PCRE2_LIBS)
# This build also runs the rows of half a gigabyte and more (a few seconds
# and about a gigabyte of memory); the other builds leave them out.
test_rowfind_CPPFLAGS = $(AM_CPPFLAGS) $(ROWFIND_TEST_HOOKS) -DWPE_ROWFIND_TEST_HUGE_ROWS
test_rowfind_nojit_SOURCES = tests/test_rowfind.c we_rowfind.c we_rowfind_dialect.c we_fmt.c
test_rowfind_nojit_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_nojit_LDADD = $(PCRE2_LIBS)
test_rowfind_nojit_CPPFLAGS = $(AM_CPPFLAGS) $(ROWFIND_TEST_HOOKS) -DWPE_ROWFIND_TEST_NO_JIT
test_rowfind_utfcheck_SOURCES = tests/test_rowfind.c we_rowfind.c we_rowfind_dialect.c we_fmt.c
test_rowfind_utfcheck_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_utfcheck_LDADD = $(PCRE2_LIBS)
test_rowfind_utfcheck_CPPFLAGS = $(AM_CPPFLAGS) $(ROWFIND_TEST_HOOKS) -DWPE_ROWFIND_TEST_UTFCHECK
test_rowfind_split_SOURCES = tests/test_rowfind.c we_rowfind.c we_rowfind_dialect.c we_fmt.c
test_rowfind_split_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_split_LDADD = $(PCRE2_LIBS)
test_rowfind_split_CPPFLAGS = $(AM_CPPFLAGS) $(ROWFIND_TEST_HOOKS) -DWPE_ROWFIND_TEST_FORCE_SPLIT
# The bound build lowers the longest engine text to a megabyte, so the rows
# at and past the limit (an ASCII row, a row of stray bytes) run in no time
# and without the memory of a row of half a gigabyte.
test_rowfind_bound_SOURCES = tests/test_rowfind.c we_rowfind.c we_rowfind_dialect.c we_fmt.c
test_rowfind_bound_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_bound_LDADD = $(PCRE2_LIBS)
test_rowfind_bound_CPPFLAGS = $(AM_CPPFLAGS) $(ROWFIND_TEST_HOOKS) -DWPE_ROWFIND_TEST_ENGINE_MAX=1048576

# The case fold of Find: we_rowfind_fold.h alone, made by
# tools/gen-rowfind-fold.py from the Unicode data.  Every scalar is asked of
# the lookup, and the count, the length changing count and the digest are
# held against the header's own, so the line it prints reads the same on
# every system.  tests/test_rowfind_fold_table.py regenerates the header.
test_rowfind_fold_SOURCES = tests/test_rowfind_fold.c we_rowfind_fold.h
test_rowfind_fold_CFLAGS = $(TEST_CFLAGS)

# The dialect Find is typed in, said to PCRE2: we_rowfind_dialect.c alone,
# text in and text out.  Every line of the translation table, every refusal
# with its sentence, and (where the C library is glibc) the same texts
# compiled and run by glibc, so the two engines are held to one meaning.
test_rowfind_dialect_SOURCES = tests/test_rowfind_dialect.c we_rowfind_dialect.c we_rowfind_dialect.h we_fmt.c
test_rowfind_dialect_CFLAGS = $(TEST_CFLAGS) $(PCRE2_CFLAGS)
test_rowfind_dialect_LDADD = $(PCRE2_LIBS)

# The key decoder's table: we_keymap.c alone, no editor and no display
# library.  Every bound pair has one row, the curses, keysym and escape
# sequence forms of a key give the same code, a chord the Debug menu shows is
# decoded, and an unbound key gives 0 and never a letter.
test_keymap_SOURCES = tests/test_keymap.c we_keymap.c we_bindings.c
test_keymap_CFLAGS = $(TEST_CFLAGS)

# The key space (we_keycode.h): text and keys never share a number.  The
# predicates partition every code, a decoded character is text or U+FFFD, no
# key table row, chord or Alt code is text, no code a key table can fold from
# a typed character differs from it, and the UTF-8 encoder writes a key as
# U+FFFD and never as invalid bytes.  Header only plus the two tables.
test_keyspace_SOURCES = tests/test_keyspace.c we_keymap.c we_bindings.c
test_keyspace_CFLAGS = $(TEST_CFLAGS)

# The terminal's key decoder (we_keydec.c): fed one token at a time, it keeps
# a letter whose bytes come apart and gives the same events however the bytes
# are split.  Links the key table only: no curses, no descriptor, no clock.
test_keydec_SOURCES = tests/test_keydec.c we_keydec.c we_keymap.c we_bindings.c
test_keydec_CFLAGS = $(TEST_CFLAGS)

# Which letter each byte of an 8-bit codeset is (we_codeset.c), asked by the
# codeset's name in the C locale, so no locale has to be installed.
test_codeset_SOURCES = tests/test_codeset.c we_codeset.c
test_codeset_CFLAGS = $(TEST_CFLAGS)
test_codeset_LDADD = $(LIBICONV)

# The owner of a work that holds the key loop (we_cancel.c) with the keys, the
# clock and the end request scripted: one look per interval however often the
# work asks, an Esc ahead of the work never stops it, a WHOLE or finished level
# is never cut, finish is the last ask, and the editor's end closes every work.
test_work_SOURCES = tests/test_work.c we_cancel.c we_fmt.c
test_work_CFLAGS = $(TEST_CFLAGS) -O2

# The key bindings (we_bindings.c) and the bottom bars built from them
# (we_bars.c), no editor and no display.  Every key code in both styles gives
# what the dispatchers gave before the keys became data, the Ctrl-K, Ctrl-O
# and Ctrl-G letters and the two single-key questions the same, every bar
# entry has the label, column, highlight and click code it had, and the rules
# of the table hold (no key bound twice, one bar key per action and style).
test_bindings_SOURCES = tests/test_bindings.c we_bindings.c we_bars.c we_fit.c we_grid.c
test_bindings_CFLAGS = $(AM_CFLAGS)

# The menu table (we_menus.c) and the key table, no editor: the rows, the
# three bars, the filter that decides a row from the key style, block mode,
# editor mode and display, and the rule that no menu Alt letter is a bound
# key.  Built with WPE_MENU_TABLE_ONLY the rows name no function and the
# builder is left out, so the test links with no editor symbol.
test_menus_SOURCES = tests/test_menus.c we_menus.c we_bindings.c
test_menus_CFLAGS = $(AM_CFLAGS)
test_menus_CPPFLAGS = $(AM_CPPFLAGS) -DWPE_MENU_TABLE_ONLY

# The palette's commands (we_commands.c): every menu item is a command, the
# key shown beside one is the key table's, and the search ranks a whole word
# before scattered letters.  The menu table is built without the editor's
# functions, as test_menus does.
test_commands_SOURCES = tests/test_commands.c we_commands.c we_menus.c we_bindings.c we_fmt.c we_number.c WeString.c
test_commands_CFLAGS = $(AM_CFLAGS)
test_commands_CPPFLAGS = $(AM_CPPFLAGS) -DWPE_MENU_TABLE_ONLY

# The children's owner: we_child.c with the fd loop only (the status line is a
# hook, stubbed).  Real children: twenty ending at once each report their own
# status, one that ignores SIGTERM is killed after the grace, the end returns
# at once, an end before the watch cannot be lost, a signal after the end
# (or between the reap and the report) reaches nobody, a forgotten child
# leaves no callback, timer or slot, a full table or a full loop starts
# nothing, and the whole group is ended.  Its specs are built by hand, not
# by a start plan, so this one program is built with the refusal of
# unplanned starts off (WPE_CHILD_MECHANICS_TEST); tests/check-start-plan.sh
# fails if any other target or the editor names that switch.
test_child_SOURCES = tests/test_child.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_child_CFLAGS = $(TEST_CFLAGS) -DWPE_CHILD_MECHANICS_TEST
test_child_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_child_LDADD = $(UTIL_LIBS)

# A read that waits survives the editor's SIGCHLD: the handler is installed
# by the editor's own function, children end during a blocking read.  Also
# the short commands' cases live in test_child.
test_childsig_SOURCES = tests/test_childsig.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_childsig_CFLAGS = $(TEST_CFLAGS)
test_childsig_LDADD = $(UTIL_LIBS)

# The child that asks a folder whether it answers: when it is given up, its
# signal goes only while the number is still its own.
check_PROGRAMS += test_far
test_far_SOURCES = tests/test_far.c we_far.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_far_CFLAGS = $(TEST_CFLAGS)
test_far_LDADD = $(UTIL_LIBS)

# git's lock on a settings file: it goes away with an editor that is killed in
# the write, and the text is whole.
check_PROGRAMS += test_gitlock
test_gitlock_SOURCES = tests/test_gitlock.c we_gitlock.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_gitlock_CFLAGS = $(TEST_CFLAGS)
test_gitlock_LDADD = $(UTIL_LIBS)

# Which descriptors a program the editor starts holds: the owner's close step
# (we_child.c) leaves it 0, 1 and 2 and what its spec names, whatever the
# editor inherited from what started it.  Built twice, as test_rowfind is:
# the second build takes the descriptor-by-descriptor loop that macOS runs, on
# any system, so Linux proves the loop and its ceiling, and it prints what the
# close step cost.
test_childfds_SOURCES = tests/test_childfds.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_childfds_CFLAGS = $(TEST_CFLAGS) -DWPE_CHILD_MECHANICS_TEST
test_childfds_LDADD = $(UTIL_LIBS)
test_childfds_loop_SOURCES = tests/test_childfds.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_childfds_loop_CFLAGS = $(TEST_CFLAGS) -DWPE_CHILD_MECHANICS_TEST -DWPE_CHILD_CLOSE_LOOP_ONLY
test_childfds_loop_LDADD = $(UTIL_LIBS)

# What the child of the editor may do between fork and exec: the graphical
# editor runs a library thread, so the child formats and allocates nothing.
# The rows that stage a lock held by another thread put the linker's --wrap
# around the calls a child must not make (stdio, the formatting calls,
# strerror) and around chdir, which a row uses to raise a signal inside the
# child.  Without a linker that has --wrap (Apple's ld) the test is built
# without those rows and reports them as SKIP.
test_childsafe_SOURCES = tests/test_childsafe.c we_testseam.c we_child.c we_procid.c we_path.c we_places.c we_read.c we_seen.c we_fdloop.c we_fmt.c
test_childsafe_CFLAGS = $(TEST_CFLAGS) -DWPE_CHILD_MECHANICS_TEST
test_childsafe_LDADD = $(UTIL_LIBS) $(PTHREAD_LIBS)
if HAVE_LD_WRAP
test_childsafe_CFLAGS += -DWPE_TEST_LD_WRAP=1
test_childsafe_LDFLAGS = -Wl,--wrap=fprintf -Wl,--wrap=__fprintf_chk -Wl,--wrap=fputc \
  -Wl,--wrap=fputs -Wl,--wrap=fwrite -Wl,--wrap=fflush -Wl,--wrap=putc \
  -Wl,--wrap=snprintf -Wl,--wrap=__snprintf_chk -Wl,--wrap=vsnprintf \
  -Wl,--wrap=__vsnprintf_chk -Wl,--wrap=strerror -Wl,--wrap=strerror_r \
  -Wl,--wrap=__xpg_strerror_r -Wl,--wrap=chdir
endif

# The hang guard every C test that starts a child arms (tests/test_watchdog.h),
# tested: an alarm names what did not finish, XWPE_TEST_WAIT_SCALE (a float)
# stretches it, earlier output survives it, and the two waits it offers
# (test_wait_child, test_wait_gone) bound themselves.  The runner that ends a
# whole test after SECS is tests/with-deadline.sh, tested by
# tests/check-with-deadline.sh.
check_PROGRAMS += test_watchdog
test_watchdog_SOURCES = tests/test_watchdog.c tests/test_watchdog.h tests/child_state.h
test_watchdog_CFLAGS = $(TEST_CFLAGS)

# The one reader of "is this process alive" for the C tests
# (tests/child_state.h): the process table of each system (Linux /proc,
# FreeBSD KERN_PROC, NetBSD KERN_PROC2, OpenBSD KERN_PROC), never
# kill(pid, 0), which finds a zombie.  Its canary makes a child run, end
# without being waited for, and be waited for, and the reader must say
# running, zombie, gone on every system; tests/check-child-state.sh fails a
# test that asks kill or killpg with the signal 0 outside the owners.
check_PROGRAMS += test_child_state
test_child_state_SOURCES = tests/test_child_state.c tests/child_state.h tests/test_watchdog.h
test_child_state_CFLAGS = $(TEST_CFLAGS)

# The test includes we_fdloop.c itself (the id counter is private to it), so
# the file is not listed here again: it would be defined twice.
test_fdloop_SOURCES = tests/test_fdloop.c tests/test_loop_until.h
test_fdloop_CFLAGS = $(TEST_CFLAGS)

# One owner of how a session ends (we_sessend.[ch]): the five ways a language
# server, a debug adapter or the build server can end are signals to it, the
# first one wins, and its end fails the client's request table once and tells
# the client's host once, from the loop.  Its rows are the owner's contract
# (a signal is never answered inside the call that made it, a drain hands over
# what the child already wrote, a close asked inside a continuation waits for
# the loop), and they link the loop, which the owner owes its tell to.
check_PROGRAMS += test_sessend
test_sessend_SOURCES = tests/test_sessend.c we_sessend.c we_sessend.h we_fdloop.c \
  tests/test_loop_until.h tests/test_watchdog.h
test_sessend_CFLAGS = $(TEST_CFLAGS)

# Debugger start path unit test: we_debpath.c only, no editor, always runs.
# A source path too long to hand to a debugger is refused whole, never cut;
# no file system lets the editor be driven into that case, so it is checked
# here at the exact buffer edge.  The same for the terminal's device name the
# debugger's helper script sends, which no kernel names long enough to fill
# its array: the rows drive a pipe with a name of exactly the array's size and
# one byte over, which is what read one byte past it.  Worth building under
# asan as well: that read is only visible there.
test_debpath_SOURCES = tests/test_debpath.c we_debpath.c we_fmt.c we_fdloop.c
test_debpath_CFLAGS = $(TEST_CFLAGS)

# Debugger session state unit test: we_debsess.c only, no editor, no
# debugger, always runs.  What gdb, pdb, jdb and a68g print (transcripts in
# tests/transcripts/) is read into the session as the editor reads it: watch
# values and errors, the frame a stop marks, pdb's and a68g's stop lines,
# and jdb's set answer written into the middle of a breakpoint hit.
test_debsess_SOURCES = tests/test_debsess.c we_debsess.c we_gdbmi.c we_fmt.c
test_debsess_CFLAGS = $(TEST_CFLAGS)

# gdb/MI parser unit test: we_gdbmi.c and we_debsess.c only, no editor, no
# debugger, always runs.  What gdb 18.1 printed in MI mode (transcripts in
# tests/transcripts/gdb-mi-*.txt) is parsed into records, cut into lines
# at every byte position, and taken into the session: the stop's file and
# line, a breakpoint answered or refused with gdb's words, a SIGINT stop
# told from the user's, the exit code, and the console words for Messages.
test_gdbmi_SOURCES = tests/test_gdbmi.c we_gdbmi.c we_debsess.c we_fmt.c
test_gdbmi_CFLAGS = $(TEST_CFLAGS)

# Debugger request engine unit test: we_debreq.c only, no editor, no
# debugger, always runs.  A fake clock and a transcript stand for the world:
# the deadline and the waiting line, requests going out one at a time with
# the queue's bound, cancel ending every request, and a stop line that comes
# in the middle of an answer going to the editor instead of the request.
test_debreq_SOURCES = tests/test_debreq.c we_debreq.c we_fmt.c
test_debreq_CFLAGS = $(TEST_CFLAGS)

# Debugger keys unit test: we_debkeys.c only, no editor, always runs.  What
# every kind of key gets in every state of the session, the queue's order,
# its bound, what a drop names and what a line put above a kept Go to cursor
# does to it.
test_debkeys_SOURCES = tests/test_debkeys.c we_debkeys.c we_fmt.c
test_debkeys_CFLAGS = $(TEST_CFLAGS)

# Dropdown highlight unit test: we_menurows.c only, no editor, always runs.
# Wrap at both ends, step over dividers, the open/Home/End rows, the edge
# menus no editor menu has today -- in microseconds, where the pyte suite
# needs an editor and a pseudo-terminal per case.
test_menurows_SOURCES = tests/test_menurows.c we_menurows.c
test_menurows_CFLAGS = $(TEST_CFLAGS)

# Mouse queue drain unit test: we_mousedrain.c only, no curses, always runs.
# A curses whose getmouse() answers "ok, empty event" forever (OpenBSD's) must
# not leave the drain spinning; the test has its own alarm so a hang is a failure.
test_mousedrain_SOURCES = tests/test_mousedrain.c we_mousedrain.c
test_mousedrain_CFLAGS = $(TEST_CFLAGS)

# The console mouse's callback with a stand-in for libgpm: the end of gpmd
# takes its descriptor off the loop (skipped when built without libgpm).
test_gpm_ended_SOURCES = tests/test_gpm_ended.c we_gpm.c
test_gpm_ended_CFLAGS = $(AM_CFLAGS)

test_outtrim_SOURCES = tests/test_outtrim.c we_outtrim.c
test_outtrim_CFLAGS = $(TEST_CFLAGS)

# The string a signal handler writes to give the terminal back: we_termrelease.c
# only, no curses, always runs.
test_termrelease_SOURCES = tests/test_termrelease.c we_termrelease.c
test_termrelease_CFLAGS = $(TEST_CFLAGS)

# The lines of the crash file (we_crash_say.h): a write the system cut short,
# interrupted, failed or left at nothing, and the whole line each one leaves.
# The header is the writer, so the test links nothing of the editor and its
# own write is the recorder; always runs (no skip).
test_crash_say_SOURCES = tests/test_crash_say.c we_crash_say.h
test_crash_say_CFLAGS = $(TEST_CFLAGS)

# The helper a test runs an external setup tool with: its exit status decoded
# and the last lines of its output on failure (tests/test_tool_say.h).
check_PROGRAMS += test_tool_say
test_tool_say_SOURCES = tests/test_tool_say.c tests/test_tool_say.h
test_tool_say_CFLAGS = $(TEST_CFLAGS)

# Clipboard helpers unit test: RFC 4648 base64 + OSC 52 framing (we_clip.c
# and the owner of its sentences, no editor/X11). Always runs (no skip).
test_clipboard_SOURCES = tests/test_clipboard.c we_clip.c we_fmt.c
test_clipboard_CFLAGS = $(TEST_CFLAGS)

# The look at a source's headers (we_headers.c), without the editor.
test_checkheader_SOURCES = tests/test_checkheader.c we_testseam.c we_headers.c we_progname.c we_path.c we_places.c we_read.c we_seen.c we_startplan.c we_startcmd.c we_child.c we_procid.c we_fdloop.c we_debreq.c we_fmt.c
test_checkheader_CFLAGS = $(TEST_CFLAGS)
test_checkheader_LDADD = $(UTIL_LIBS)

test_fl_sel_len_SOURCES = tests/test_fl_sel_len.c
test_fl_sel_len_CFLAGS = $(TEST_CFLAGS)
test_fl_sel_len_LDFLAGS =

test_syntax_def_SOURCES = tests/test_syntax_def.c
test_syntax_def_CFLAGS = $(TEST_CFLAGS)
test_syntax_def_LDFLAGS =

# The row walker (we_synrow.c), alone: a table of rows with the class of every
# byte and the state handed on, and a fuzz over every language the shipped
# syntax_def holds, read by the real parser (WeSyntax.c) with the stubs of
# tests/stub_synrow_parser.c.  Every fuzz row sits in a block of exactly its
# length, so a sanitizer build reports a read past a row where it happens.
test_synrow_SOURCES = tests/test_synrow.c we_synrow.c WeSyntax.c WeString.c WeExpArr.c we_path.c we_fmt.c we_fit.c we_grid.c tests/stub_synrow_parser.c
test_synrow_CFLAGS = $(TEST_CFLAGS)
test_synrow_LDFLAGS =

# A syntax_def with a negative or far too large count: the parser gives that
# language up with an error box and allocates nothing from the count.
test_syntax_counts_SOURCES = tests/test_syntax_counts.c WeSyntax.c WeString.c WeExpArr.c we_path.c we_fmt.c we_fit.c we_grid.c tests/stub_synrow_parser.c
test_syntax_counts_CFLAGS = $(TEST_CFLAGS)
test_syntax_counts_LDFLAGS =

# The symbols of a text (we_symbols.c): the names the scan lists for every
# language of the shipped syntax_def, read through the editor's own loader
# (tests/symbols/languages.tsv has one line per group, and fails both ways),
# and the rules of the scan one by one over small texts.
test_symbols_SOURCES = tests/test_symbols.c we_testseam.c we_symbols.c we_synrow.c WeSyntax.c WeExpArr.c WeString.c we_places.c we_path.c we_fmt.c we_fit.c we_read.c we_seen.c we_grid.c
test_symbols_CFLAGS = $(TEST_CFLAGS)

# LSP Doctor dedup unit test: the pure e_lsp_doc_is_new gate (re-pushed Doctor
# rendered only when changed; reset per session shows it again).  we_lsp.c only.
test_lsp_doctor_SOURCES = tests/test_lsp_doctor.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_doctor_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_doctor_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# The owner of the language server's columns (we_lsp_pos.c) alone: the units
# of every glyph shape in both encodings, the two conversions and their
# clamps, the rows of a text, the offer and the answer, and the decoder.
test_lsp_positions_SOURCES = tests/test_lsp_positions.c we_lsp_pos.c
test_lsp_positions_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_positions_LDADD = $(JSONC_LIBS)

# LSP semantic-tokens decode unit test: the pure delta-decode (we_lsp_pos.c).
test_lsp_semantic_SOURCES = tests/test_lsp_semantic.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_semantic_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_semantic_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP requests answered on the loop: each answer reaches its own request,
# the server's own requests are answered meanwhile, Esc, the deadline, the
# server's end and the close.  The test plays the server itself.
test_lsp_requests_SOURCES = tests/test_lsp_requests.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_requests_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_requests_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# Semantic-token truecolor palette unit test: pure token->RGB-slot lookup.
test_lsp_truecolor_SOURCES = tests/test_lsp_truecolor.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_truecolor_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_truecolor_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# DAP transport and start-machine unit test: the engine + json-c, no xwpe,
# no adapter (the test plays one on a loopback socket).  we_dap_sync.c, the
# engine's calls that wait, is linked into these tests only: the editor
# follows the engine from its loop and never waits on an adapter.  An
# adapter starts through its start plan (we_startplan.c, with its store
# we_startcmd.c), in these tests too.
test_dap_SOURCES = tests/test_dap.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_dap.c we_sessend.c we_dap_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_dap_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_dap_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# DAP engine integration test: drives a real `dlv dap` (SKIPs without dlv+go).
test_dap_dlv_SOURCES = tests/test_dap_dlv.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_dap.c we_sessend.c we_dap_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_dap_dlv_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_dap_dlv_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# DAP stdio transport integration test: drives a real `gdb --interpreter=dap`
# on a rustc-built binary (the Rust slice).  SKIPs without gdb+rustc.
test_dap_gdb_SOURCES = tests/test_dap_gdb.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_dap.c we_sessend.c we_dap_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_dap_gdb_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_dap_gdb_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# Same stdio transport against `lldb-dap` (the LLVM adapter; native on macOS).
# SKIPs without lldb-dap+rustc.
test_dap_lldb_SOURCES = tests/test_dap_lldb.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_dap.c we_sessend.c we_dap_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_dap_lldb_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_dap_lldb_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# JVM/Scala path: BSP bootstrap (we_bsp.c) + DAP TCP-client transport against a
# real scala-cli/Bloop.  SKIPs without scala-cli; slow on a cold coursier cache.
test_dap_scala_SOURCES = tests/test_dap_scala.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_bsp.c we_bsp_sync.c we_dap.c we_sessend.c we_dap_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_dap_scala_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_dap_scala_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# How the build server's launcher is ended, against a fake launcher (the test
# program itself); no scala-cli needed.  The close returns at once and the
# children's owner (we_child.c) ends the launcher on the fd loop, with no
# exit descriptor, the same on every system.
test_bsp_close_SOURCES = tests/test_bsp_close.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_bsp.c we_sessend.c we_bsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_bsp_close_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_bsp_close_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP engine: drives a real Metals language server on a single Scala file
# (hover/definition/completion/diagnostics).  SKIPs without metals + scala-cli.
test_lsp_scala_SOURCES = tests/test_lsp_scala.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_scala_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_scala_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP engine, breadth: drives a real clangd on a single C file with the SAME
# engine (only language id + spawned command differ).  Fast (no JVM/build
# server).  SKIPs without clangd.
test_lsp_clangd_SOURCES = tests/test_lsp_clangd.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_clangd_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_clangd_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP engine, breadth: drives a real Python server (pyright or pylsp) on a single
# .py file -- whichever is installed -- with the SAME engine.  SKIPs without one.
test_lsp_python_SOURCES = tests/test_lsp_python.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_python_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_python_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP engine, breadth: drives a real gopls on a single .go file in a tiny module.
# SKIPs without gopls + go.
test_lsp_gopls_SOURCES = tests/test_lsp_gopls.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_gopls_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_gopls_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# LSP engine, breadth: drives a real rust-analyzer on a single .rs file in a tiny
# crate.  Slowest (indexes std on cold start).  SKIPs without rust-analyzer + cargo.
test_lsp_rust_SOURCES = tests/test_lsp_rust.c we_testseam.c we_places.c we_path.c we_read.c we_seen.c we_lsp.c we_sessend.c we_lsp_pos.c we_lsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c we_traceline.c
test_lsp_rust_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_lsp_rust_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)

# What this build contains: tests/check-build-config.sh is first, so a run's
# log opens with the line `we --version` prints, and fails when configure, the
# binary and the feature lists above do not say the same thing.
#
# tests/check-window-kind.sh follows it: a window's payload is asked through
# we_winkind.c, the compiler still refuses a payload of the wrong kind, and
# every write to the window stack is counted by the owner.
TESTS = tests/check-build-config.sh tests/check-window-kind.sh tests/check-symbols-languages.sh test_synrow test_syntax_counts test_symbols test_lsp_positions test_checkheader test_fl_sel_len test_syntax_def test_fdloop test_clipboard test_lsp_doctor test_lsp_semantic test_lsp_truecolor test_dap test_dap_dlv \
  test_dap_gdb test_dap_lldb test_dap_scala test_bsp_close test_lsp_requests \
  test_lsp_scala test_lsp_clangd test_lsp_python test_lsp_gopls test_lsp_rust test_debpath test_debsess test_debreq test_debkeys test_gdbmi test_menurows test_mousedrain test_termrelease \
  test_brkmatch test_child test_childsig test_childfds test_childfds_loop test_childsafe test_keymap test_keyspace test_keydec test_codeset test_bindings test_menus test_commands test_paint test_paint_loop test_splice test_lineend test_write_owner test_fileop test_startcmd test_startplan test_gdbtrust test_path test_path_say test_progname test_fieldtake test_layout test_rowfind test_rowfind_nojit test_rowfind_utfcheck test_rowfind_split test_rowfind_bound test_rowfind_fold test_rowfind_dialect test_listsel test_listorder test_helpbuf test_number_parse test_errpat test_optval test_optline test_fmt test_numtext test_winkind test_winkind_open test_crash_say test_work

# One owner of input and of waiting: tests/check-one-owner.sh reads the
# undefined symbols of the editor's own objects (the list below) with $(NM)
# and fails when code outside the loop and the displays waits or reads on
# its own.  Offenders still to go are in tests/one-owner.allow.
TESTS += tests/check-one-owner.sh
TESTS += test_far
TESTS += test_gitlock
TESTS += test_built_lines_unit

# The waiting words and the probe have one owner (we_ai_live.c) and one
# reader of the stream's phase: tests/check-ai-liveness.sh keeps the server
# probe, the stream accessors, the retry counter and the notice words where
# they belong.
TESTS += tests/check-ai-liveness.sh

# The editor's own C stays readable as the sweep changes it:
# tests/check-maintainability.sh measures the preprocessed sources with this
# build's own flags.  No f() declaration, no extern of a header's symbol, no
# getenv("XWPE_...") outside its owners and the terminal's mouse symbols in
# we_term.c are counted per file in tests/maintainability.allow (a count may
# only fall); the per-file and tree ceilings are reported, not enforced yet.
TESTS += tests/check-maintainability.sh

# The expanding array's size check (tests/test_exparr.c).
TESTS += test_tool_say test_exparr test_rundir test_treedrop test_thumb test_page test_click_time

# The records of an editor that ends without its end are kept in every build
# (the run folder's record), so their rows are not the assistant's.
check_PROGRAMS += test_journal test_procid test_ai_instr test_ai_hostinit
TESTS += test_journal test_procid test_ai_instr test_ai_hostinit
# What a hosted engine says of itself at its start, judged against what the editor asked (we_ai_hostinit.c).
test_ai_hostinit_SOURCES = tests/test_ai_hostinit.c we_ai_hostinit.c we_fmt.c
test_ai_hostinit_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_hostinit_LDADD = $(JSONC_LIBS)
# Which project instruction files changed since the last session in a folder (we_ai_instr.c).
test_ai_instr_SOURCES = tests/test_ai_instr.c we_ai_instr.c we_testseam.c we_journal.c we_procid.c we_write.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_runhash.c
test_ai_instr_CFLAGS = $(TEST_CFLAGS)
test_ai_instr_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_ai_instr_LDADD = $(UTIL_LIBS)
# The records of an editor that ends without its end (we_journal.c): the head
# and the owner line, the write that is whole or absent, the strict read, who
# is still running, and the replay of each kind, on real files the test makes.
test_journal_SOURCES = tests/test_journal.c tests/procid_expect.h we_testseam.c we_journal.c we_procid.c we_write.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_runhash.c
test_journal_CFLAGS = $(TEST_CFLAGS)
test_journal_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_journal_LDADD = $(UTIL_LIBS)
# Which process a pid is now and which boot this is (we_procid.c): the Linux stat line read
# from its last parenthesis, a start time, a pid that is gone, and the boot words that are no
# id.  The test includes we_procid.c itself (it reads the owner's pure functions), so it is not listed.
test_procid_SOURCES = tests/test_procid.c tests/procid_expect.h tests/child_state.h tests/test_watchdog.h we_testseam.c we_read.c we_seen.c we_path.c we_fmt.c
test_procid_CFLAGS = $(TEST_CFLAGS)
test_procid_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_procid_LDADD = $(UTIL_LIBS)

# The test hang guard and the per-test deadline runner (see test_watchdog).
TESTS += test_watchdog tests/check-with-deadline.sh
# The BSD job's runner of test files, each with its own deadline and verdict.
TESTS += tests/check-rows-side-by-side.sh
TESTS += test_child_state tests/check-child-state.sh
TESTS += tests/check-seen-rows.sh

# The console mouse stops being watched when gpmd ends.
check_PROGRAMS += test_gpm_ended
TESTS += test_gpm_ended

# The capture of a program's output keeps its newest text below a size.
check_PROGRAMS += test_outtrim
TESTS += test_outtrim

# The window owner alone ends and releases windows.  F1-F6 check the old name,
# drop/reap sites, structured uses after close, persistent holder notices,
# private stack walks, and sanitizer poison.  --selftest proves each canary.
TESTS += tests/check-window-life.sh
if HAVE_ASAN_UNITS
TESTS += test_winlife_poison
endif

# The BSD CI's list of known failures reports what it must (NEW, STALE, NO ROW
# LOG, NO SUMMARY, CHECK FAILED), so Linux runs its own self-test.
TESTS += tests/check-bsd-known-failures.sh

# The folder and the premises of a test that sets a special bit or a mode
# that keeps a user out come from one helper (tests/testdir.h, tested by
# test_testdir); tests/check-mode-premise.sh fails a test that does it
# without.
TESTS += test_testdir tests/check-mode-premise.sh
TESTS += test_interpose tests/check-interpose.sh

# The owner of "is this the object I saw" (we_seen.c, tested by test_seen):
# a record kept from an earlier moment is judged SAME, OTHER or UNSURE, never
# by an inode number alone.
TESTS += test_seen
if HAVE_MNTENT
TESTS += test_seen_list test_walk_list
endif

# The owner of reading a file by a name the editor did not choose
# (we_read.c, tested by test_read_owner): no open waits, the object is the
# kind asked for, the bytes are bounded, and a refusal says which.
TESTS += test_read_owner

# The owner of the work that is pending when the editor ends (we_endwork.c,
# tested by test_endwork): the one question, what its answer settles, and the
# note an end nobody was asked about leaves for the next start.
TESTS += test_endwork

# One owner of what the editor decides about a program it starts: the
# start plan (we_startplan.c).  Every line of the start sites that builds a
# command line, a working folder or a shell line, or names a folder's
# program keys, is counted per function in tests/start-plan.allow, with
# the pass that moves it into a plan; the counts may only fall.
TESTS += tests/check-start-plan.sh

# The release tarball carries every tracked file: a header or a test that git
# tracks but Makefile.am never names is missing from a packager's build or
# `make check` without any message.  tests/check-dist-files.sh names each one;
# what is tracked on purpose and not shipped is in tests/dist-files.allow.
TESTS += tests/check-dist-files.sh

# install.sh installs packages, so it is tried only against stand-ins that
# record their calls: tests/check-install-script.sh runs it for every system it
# knows, with a sudo that refuses, a step that fails, paths with blanks and
# --dry-run, and its canaries change one line of the script and need a row to
# turn red.  tests/check-install-pages.sh holds that its table of package names
# is the one the install pages and the README print.
TESTS += tests/check-install-script.sh
TESTS += tests/check-install-pages.sh

# The suite's runner picks its python from PY, an existing tests/.venv or the
# system, and reaches the network only when XWPE_TEST_BOOTSTRAP=1 asks it to.
# tests/check-run-tests-python.sh runs a copy of it against a stand-in python3
# and pip and fails when a run installs something nobody asked for.
TESTS += tests/check-run-tests-python.sh

# The sanitizer build is made in a copy of the tree.  tests/check-asan-copy.sh
# fails when an edit saved while the last one compiled would not be compiled.
TESTS += tests/check-asan-copy.sh

# One owner of which keys may answer a question: wpe_paint_ask_key
# (we_paint.c) drops what was typed before the question was shown, through the
# display's one table entry.  tests/check-question-typeahead.sh fails when a
# reader of keys is not classified in tests/question-typeahead.allow, when the
# drop is called around its desk entry or a terminal flush comes back, when a
# question is built or measured by hand, or when a display lacks the entry.
TESTS += tests/check-question-typeahead.sh

# One owner of the helper's own restrictions (Landlock and seccomp):
# we_contain_lock.c.  tests/check-contain-lock.sh fails when another source
# file names those system calls, when the architecture check does not come
# before the table, or when the helper forks before it restricts itself.
TESTS += tests/check-contain-lock.sh

# The command line of xwpe-contain (we_contain_face.c) reads words and asks the
# owner: tests/check-contain-face.sh fails when it builds a sandbox, sets a
# limit or starts a child itself, or when the helper's own forms reach it.
TESTS += tests/check-contain-face.sh

# The variables a lane may not set are read from the table the sandbox sets
# them from (contain_sandbox_env), not from a second list:
# tests/check-contain-env-names.sh fails when the refusal keeps its own.
TESTS += tests/check-contain-env-names.sh

# One table of floor holds per step, one judge, the enforcer in the helper
# (we_contain_proto.h).  tests/check-contain-floor.sh fails when the editor
# reads a Landlock version, when the floor is written a second time, or when
# the helper refuses with an exit number a command can choose.
TESTS += tests/check-contain-floor.sh

# One door for what code that runs on its own puts on the screen: a
# callback (a child's end, a readable descriptor, a timer, an answer) asks
# the paint owner and does not draw while a box may be open.
# tests/check-callback-paints.sh follows the calls from every function whose
# address is taken and fails when one reaches a drawing primitive that
# tests/callback-paints.allow does not count; the counts may only fall.
TESTS += tests/check-callback-paints.sh
# A file that waits for a child or selects includes the header for it: on Linux
# another header brings it, on the BSDs the build ends (tests/check-own-headers.sh).
TESTS += tests/check-own-headers.sh
# No look of a user by name in the editor's thread: a slow name service would
# hold the screen where Esc does not reach (tests/check-name-service.sh).
TESTS += tests/check-name-service.sh
# tests/check-ai-question-net.sh names an opener of an assistant's question
# that does not go through the net (wpe_ai_question_opens, wpe_ai_question_key).
TESTS += tests/check-ai-question-net.sh
# tests/check-assistant-focus.sh names a function of the assistant that puts a
# window in front outside the step of a user's key.
TESTS += tests/check-assistant-focus.sh
# tests/check-engine-start.sh names a start of the hosted engine that does not
# stand behind the session's checkpoint.
TESTS += tests/check-engine-start.sh

# A text that does not fit its cells is fitted by we_fit.c and drawn by
# e_pr_text, never cut by hand.  tests/check-path-fit.sh fails on a byte cut
# for a width, an inline "..." and a draw of fitted text by the byte drawers;
# the sites still to move are counted in tests/path-fit.allow, which may only
# shrink.
TESTS += tests/check-path-fit.sh

# One owner of how the assistant quotes a word for /bin/sh:
# wpe_ai_shell_quote.  tests/check-shell-quote.sh fails when a string in
# we_ai*.c holds a hand-written '%s'.
TESTS += tests/check-shell-quote.sh

# A terminal that runs the editor's script names WPE_STARTPLAN_SHELL and the
# script as separate carrier words.  tests/check-terminal-shell.sh fails when
# a login shell, a bare -c or a literal /bin/sh interpreter reappears there.
TESTS += tests/check-terminal-shell.sh

# One record of every version the CI pipelines run (tests/ci-versions.txt):
# tests/check-ci-versions.sh fails when a workflow, ci-run.sh or run-tests.sh
# disagrees with it, on a -latest runner label, an action not pinned by SHA
# or two versions of one action.  It exits 77 where .github is absent (a
# source tarball).  Offline; the record's age is checked by codeql.yml.
TESTS += tests/check-ci-versions.sh

# One owner of how the assistant's children are held (we_contain.c): every
# program the assistant starts goes through wpe_contain_start with the profile
# of what it is, and the start gate refuses one that names none.
# tests/check-contain-sites.sh fails when a we_ai*.c starts a child itself,
# spells WPE_CHILD_ORIGIN_AI, passes no profile, keeps an old capture face
# that took none, or an exec appears outside we_child.c.
TESTS += tests/check-contain-sites.sh

# One owner of every question put to the editor's git (we_ai_ws.c): the answer
# of a yes/no question is the exit number of its line, read in one place, so a
# sandbox that would not start or a git that gave no answer is never read as a
# "no".  tests/check-git-question.sh fails when a start of the editor's git
# passes no status, a function that starts one reads words of its output, the
# numbers of a start's end are named outside the owner, a start's status is
# not classified, a reply is thrown away, the question numbers of
# tests/git_questions.py differ from the C table, a start's end is made with
# no kind, a start is reached through a pointer, or a value line hides git's
# failure behind echo (tests/check-git-question.allow holds what a later pass
# still moves).
TESTS += tests/check-git-question.sh

# A write request of the hosted engine is read, never built or changed: tests/check-host-write-act.sh
# fails when "updatedInput" is written anywhere but host_answer_permission or with anything but the
# request's own object, when a reader builds or changes a json object, or when a write tool of the
# editor's list has no reader.
TESTS += tests/check-host-write-act.sh

# One owner of what a command's result holds: the programs the sandbox puts in
# front of the command write on a stream the editor reads apart (the trace),
# never on the command's own.  tests/check-contain-words.sh fails when the
# helper writes descriptor 2 or runs the command outside the two functions
# that own them, when the stream is read outside the child owner's one reader,
# or when the stream options or the shell form are spelled in a second place.
TESTS += tests/check-contain-words.sh

# One owner of what the open network gives a command for names: the forward to
# the machine's resolver is the one exception to "nothing of the machine is
# mapped in", and tests/check-contain-names.sh fails when the resolver file is
# named, or pasta's name options are spelled, outside their owner, when
# `--dns none` comes after the forward, when a flag that keeps the machine out
# changes, or when the forward address leaves pasta's own network or lies in a
# refused range.
TESTS += tests/check-contain-names.sh

# One owner of how a tool step of the assistant ended (we_ai_step.h): the
# outcome is an enum, the text travels through an out-parameter, and no code
# tells a waiting step from a finished one by the identity of a pointer.
# tests/check-ai-tool-step.sh fails when a file compares a pointer with a
# static object, returns a static or a literal through a freeable pointer,
# returns an outcome of its own, drops a step's outcome, or brings back the
# old marker.  Offenders still to go are in tests/ai-tool-step.allow.
TESTS += tests/check-ai-tool-step.sh

# One owner of a model's tool line (we_ai_toolcall.c).
# tests/check-toolcall-owner.sh fails when the words the owner replaced come
# back, when a function fills a fixed array or a char * parameter by hand, when
# the outcome of a take is dropped, or when the tool marker is compared outside
# the owner.  Sites still to be classified are in tests/toolcall-owner.allow.
TESTS += tests/check-toolcall-owner.sh

# One owner of a file's line endings (we_lineend.c): no second reader or
# writer of the bytes of a line break.  Offenders still to go are in
# tests/line-ends.allow.
TESTS += tests/check-line-ends.sh

# One owner of what a row of source text is inside of (we_synrow.c): the
# painter and every reader of the next row's state go through its walk, and
# no other code reads a language's delimiters or stores a row's state.  What
# stays is in tests/syntax-row.allow.
TESTS += tests/check-syntax-row.sh

# One owner of writing the user's text (we_write.c): the only code that
# opens the user's file for writing, judges the write and builds the
# sentence a failed one says.  tests/check-write-owner.sh fails when another
# file opens a file for writing, drops or compares with numbers the result
# of a save, or spells the old message.  Offenders still to go are in
# tests/write-owner.allow, each with the pass that moves it.
TESTS += tests/check-write-owner.sh

# Every door that starts an editor in a test gives it a TMPDIR of its own, so
# its temporary folder never lies in the machine's: tests/check-editor-tmpdir.sh.
TESTS += tests/check-editor-tmpdir.sh

# One owner of reading a file or a folder by a name the editor did not
# choose (we_read.c): the only code that opens such a name.
# tests/check-read-owner.sh fails when another file opens a name for reading
# with fopen, open, opendir or a library reader, builds a read request by
# hand, or spells the words of a refusal in the owner.  Offenders still to go
# are in tests/read-owner.allow, each with the pass that moves it.
TESTS += tests/check-read-owner.sh

# One owner of waiting for the pointer while a mouse button is held
# (we_hold.c): tests/check-pointer-hold.sh fails when a loop polls the
# pointer itself (e_mshit, a bare fk_mouse), reads a display's pointer
# primitive outside its display, takes fk_mouse as a value, waits through
# fk_u_hold_wait anywhere but the owner, or when an object imports one of
# those symbols and tests/pointer-hold.allow does not name it.  The loops
# still to move are in that file, each with a count that may only fall.
TESTS += tests/check-pointer-hold.sh

# One owner of what the assistant's checkpoint knows about each path
# (we_ai_ckrec.c, tested by test_ai_ckrec): the only code that says a path was
# created, removed, moved, replaced or stayed, or that nobody can say.
# tests/check-checkpoint-record.sh fails when the checkpoint's code removes or
# renames a file outside the one function that takes a created file away, keeps
# a list of names of its own, decides "new" from a name, walks a folder around
# the owner, spells the words of a verdict, or drops what the owner returns
# (tests/checkpoint-record.allow holds what a later pass still moves).
if WPE_AI
TESTS += tests/check-checkpoint-record.sh
endif

# One owner of what a walk reads of a row: the readers of we_rowread.h are the
# only code that indexes a row, its bytes or the number of rows, in the
# bracket matcher (we_brkmatch.c) and in every file that no longer reads a
# row itself.  tests/check-brk-bounds.sh fails when any other function does,
# or when a macro or a pointer walk carries a raw read out of a reader;
# tests/row-reads.allow names, with their counts, the functions that write a
# row in place and the lines built for a call of the row owner.
TESTS += test_rowread tests/check-brk-bounds.sh

# One owner of how long a command to a debugger may be: the request engine
# (we_debreq.h).  tests/check-debug-command.sh fails when a site sizes a
# debugger command by a number of its own; the caps that are not debugger
# lines are in tests/debug-command.allow, each with its reason.
TESTS += tests/check-debug-command.sh

# What a Java source says of its classes: we_javasrc.c and the read owner it
# reads through, always runs.  A breakpoint is told to jdb by the class javac
# put its line into.
check_PROGRAMS += test_javasrc
TESTS += test_javasrc
test_javasrc_SOURCES = tests/test_javasrc.c we_testseam.c we_read.c we_seen.c we_path.c we_fmt.c
test_javasrc_CFLAGS = $(TEST_CFLAGS)

# One writer for each of the debugger's lists: the watch list is written only
# by e_d_watch_list_*, the breakpoint list only by e_d_brk_list_* and
# e_d_brk_grow, and the editor's start breakpoint is found by
# e_d_brk_start_entry, never by a position kept from when it was made.
# tests/check-debug-busy-keys.sh fails on any other writer; the watch keys
# that still edit the list in place are in tests/debug-busy-keys.allow.
TESTS += tests/check-debug-busy-keys.sh

# One owner of a file name in a command to a debugger: e_d_cmd_place
# (we_debpath.c).  tests/check-debug-place.sh fails when a source that sends to
# a debugger writes a place by hand, gives a name a place is made of to a
# format of its own, or ignores the owner's refusal; what it keeps (rows shown
# to the user) is in tests/debug-place.allow, each with its reason.
TESTS += tests/check-debug-place.sh

# One owner of the bytes of a line of gdb's machine interface: we_gdbmi.c.
# tests/check-gdbmi-record.sh fails when a site holds such a line in an array
# sized by the owner's names, when a ceiling the owner removed comes back, or
# when the one bound, E_GDBMI_RECORD_MAX, is defined or compared elsewhere.
TESTS += tests/check-gdbmi-record.sh

# One owner of a frame's row in the Stack window: the file by its last name,
# the whole path kept for Enter, and the kept rows' life.
# tests/check-stack-rows.sh fails when a row is laid out outside its two
# fillers, a frame's file is named by a second function, Enter on a gdb frame
# reads the window's text, or the kept rows are written outside their owner.
TESTS += tests/check-stack-rows.sh

# One owner of how a debugger request ended and of the words that say it: the
# request engine (we_debreq.[ch]).  tests/check-chain-outcome.sh fails when a
# step that owns a verdict has no failed, a chain ends without saying why, a
# chain is finished around the owner, the debugger's input is written
# without going through the gated writer, a sentence of a request's end is
# written outside the engine's header, a debugger names no other-prompt table,
# or the .pdbrc keyword rule comes back (tests/chain-outcome.allow holds the
# sentences of other owners, each with its reason).
TESTS += tests/check-chain-outcome.sh

# One owner of how a session ends and of when a request is registered.  A
# request is written into its client's table only after the send succeeded:
# tests/check-session-end.sh fails when the debug adapter's or the build
# server's send function fills its slot first, writes the slot another way,
# or hands the slot to another function (tests/session-end.allow holds the
# functions each clause excuses, none for this one).  It also fails when a
# failed queue leaves the fd loop by any way but its one path, when an owner
# is told inside the walk of the writers, when the state of a session's end is
# read outside its owner, or when the owed hook is named outside its owner and
# its one user (read with $(NM) from the objects).
TESTS += tests/check-session-end.sh

# The owner of how a session ends, driven: its five signals, the drain that
# hands over what the child already wrote, the table failed once, the host
# told once from the loop, and a close asked inside one of its own calls.
TESTS += test_sessend

# One owner of the key that ends a running activity (we_cancel.c): a build, a
# starting debugger, a language server's answer, an assistant's task or turn
# and the chat pane all promise Esc, and the table says which of them one Esc
# ends.  tests/check-esc-owner.sh fails when the editor's key loop tests the
# key beside the owner or calls it more than once, when a cancel of the table
# is called from a third file, when the chat pane reads Esc itself, when a
# string names Esc with no claim, loop or key name behind it, when a function
# mentions the key with no entry of its own, or when a row of the table has no
# name, no busy, no cancel, no Esc, sits under the wrong feature guard, or
# claims the key in its own window without saying which window
# (tests/esc-owner.allow holds every place that names Esc outside the table,
# each counted, so a new promise is read before it is accepted).
TESTS += tests/check-esc-owner.sh

# One place tells that a program ended while the user typed to it, whichever
# debugger says so: tests/check-program-end.sh fails on a second one.
TESTS += tests/check-program-end.sh

# One place where the egress proxy reaches out (we_ai_egress.c): a single
# connect, after the address judge; lookups only where they wait for nothing;
# no sleeps; the credential read nowhere else.
TESTS += tests/check-egress-owner.sh

# One place that asks "built with AddressSanitizer" (we_sanitize.h): no unit
# names the compiler's own macro, so gcc and clang sanitizer builds agree.
TESTS += tests/check-sanitize-owner.sh

# One owner of what network a hosted program gets (we_contain.c), and one route
# table builder whose every line fails the start: a profile that names its own
# network, a caller that picks a twin by the web switch or a route line that
# cannot fail is named.  The head's offenders are in tests/hosted-net.red until
# the owner lands.
TESTS += tests/check-hosted-net.sh

# One owner of the waiting lines at the foot of Messages (we_waitline.c): a
# build, a starting debugger, a compile for debug and a scala-cli setup each
# show one, and no other code may rewrite, delete or empty a row of Messages.
# tests/check-waitline-owner.sh fails when a function that touches Messages
# mutates its rows and tests/waitline-owner.allow does not classify it, when
# Messages is emptied outside the owner, when an output primitive does not
# bracket its append, when a handle is made or written by hand, when a
# deleted function comes back or when a waiter names no claim.
TESTS += test_waitline tests/check-waitline-owner.sh test_pmsg

# One owner of the program's unfinished line in Messages (we_progrow.c): a
# program that prints half a line and goes on after a stop or another
# writer's line keeps one row.  tests/check-program-row.sh fails when the
# owner's hooks or its writer are called from outside their places, when the
# owner's state is reachable from another file, when a function of the old
# assemblers comes back above its ceiling in tests/program-row.allow, or when
# that ceiling is above what the sources hold, when a run begin names the
# owner, or when a debugger backend has no row in tests/program-row.backends.
TESTS += test_progrow tests/check-program-row.sh

# One owner of a blocking read of a line or a name (wpe_fd_read_line in
# we_fdloop.c): tests/check-fd-reads.sh fails when a function reads a
# descriptor and tests/fd-reads.allow does not classify it, when a loop line
# could wait, when a read of one byte is made by hand, when a second function
# calls the line reader, when the owner loses its poll, its retry on a signal
# or its refusal of a wait without end, or when a session descriptor is closed
# and its number kept.
TESTS += tests/check-fd-reads.sh

# One owner of how long a path the editor holds may be (we_path.h) and of a
# dialog field's way out (we_fieldtake.h): tests/check-path-buffers.sh fails
# on an unbounded copy of a field's text, a refusal nobody reads, a call of
# e_add_arguments without its buffer's size, a second definition of the two
# numbers, a path number of a file's own, the system's PATH_MAX named outside
# the owner, and a strcpy, strcat, strncpy or sprintf nobody has judged
# (counted per function in tests/path-buffers.allow, which may only shrink).
TESTS += tests/check-path-buffers.sh test_manpat

# One owner of a help or Info token taken into fixed storage (we_helpbuf.h)
# and of a buffer row's bytes (we_buffer.c): tests/check-help-buffers.sh
# fails on an unbounded copy into a char array, a line grown by shifting its
# tail, and a row written with strcpy (tests/help-buffers.allow holds the
# sites of other readers found when the scan was first run, each with its
# reason).
TESTS += tests/check-help-buffers.sh

# One owner of a text built with a format (we_fmt.h): tests/check-fmt-writes.sh
# fails on sprintf, on a bounded write whose value is used or whose
# destination is at an offset, on a refusal of a whole text that is not read,
# and on a second spelling of the cut mark.  The bounded writes still to move
# are counted per function in tests/fmt-writes.allow, which may only shrink.
TESTS += tests/check-fmt-writes.sh

# One owner of a text value written as a line of a settings file
# (we_optline.h): tests/check-optline.sh fails on a text value printed into
# the option file or the project file without going through it.
TESTS += tests/check-optline.sh

# One owner of a number the user or a file gives the editor (we_number.c):
# tests/check-number-fields.sh fails on a second parser of an option's
# digits, a write of the five editor numbers outside the owner, a field
# without a type, a guard of a site against a value the owner already keeps
# in range, and a refusal nobody reads; what the file reader still parses by
# itself is counted in tests/number-fields.allow, and the count may only fall.
TESTS += tests/check-number-fields.sh

# One owner of the selection block mode's replacement (e_selection_run), of
# the pending auto-indent mark (the buffer owner) and of the final line break
# Save writes: tests/check-selection-mode.sh fails when a site writes the
# mark, passes the replacement's fault point or reads the selection bit by
# itself, or when e_write stops asking e_write_keeps_file_ending.  The block
# Ctrl-K B leaves open (the window's block_open) has one owner too: only
# we_buffer.c sets or clears it.
TESTS += tests/check-selection-mode.sh

# One owner of the name of what a build makes from a source (we_progname.h):
# tests/check-program-name.sh counts, per function, the cuts at a dot, the
# output suffixes in a string and the joins of a name derived on the spot;
# the functions still to move are in tests/program-name.allow, and the
# counts may only fall.
TESTS += tests/check-program-name.sh

# A document the editor moves away from is closed to the language server
# before the next is opened: tests/check-lsp-worksheet-close.sh reads
# e_lsp_focus_worksheet for the close.
TESTS += tests/check-lsp-worksheet-close.sh

# The editor never takes a terminal as its own: tests/check-tty-open.sh
# fails on an open() of a tty or pty name without O_NOCTTY.
TESTS += tests/check-tty-open.sh

# One owner of the size the Wayland surface may commit: the frame owner
# (we_wlframe.c).  tests/check-wayland-frame.sh fails when another file
# attaches, damages, commits, acknowledges a configure, sizes the buffer or
# owns the surface's event queue, when a configure listener does more than
# record, when libwayland's dispatch, roundtrip or flush is called outside the
# connection functions of we_wayland.c, and when the lost-display end has a
# third caller or a second X I/O handler.  It scans sources, so it runs on a build without the backend too.
# test_wlframe runs the owner's state machine with the compositor replaced by a
# recorder (no display); it defines the two globals the owner reads (WpeWl,
# WpeRender).
TESTS += tests/check-wayland-frame.sh

# One owner of the X11 back buffer (we_xbackbuf.c): tests/check-x11-backbuf.sh
# fails when another file creates, frees or copies the pixmap, when its handle
# is a member of anything, or when Expose is handled outside
# e_x_answer_expose.  It scans sources, so it runs on every build.
TESTS += tests/check-x11-backbuf.sh
# One owner of the X11 connection after the server is gone (WeXterm.c, beside
# its I/O error handler): tests/check-x11-lost-owner.sh fails when a call that
# can put a request on the wire, or wait for a reply, is added outside that
# owner's guard, in a function, in a macro or behind a wrapper.  It scans the
# sources and the objects' undefined symbols, so a build without X skips it.
# The functions that need no guard of their own, and why, are counted in
# tests/x11-lost-owner.allow.
TESTS += tests/check-x11-lost-owner.sh
# One place where a live window size is taken (the X11 key reader): under
# libx11-compat the hook that hands the editor a size runs inside an Xlib
# call, and tests/check-x11-resize-owner.sh fails when the size can be taken
# anywhere but inside the reader's own calls, when the bracket around such a
# call holds more than that call, or when the reader does not hand the take on
# before it reads a key.  It scans we_xterm.c, so it runs on every build.
TESTS += tests/check-x11-resize-owner.sh
# The layout walk reads no key, on any backend: tests/check-walk-reads-no-key.sh
# fails when the walk (the layout owner, the desk's callbacks, every box draw
# hook and the repaint after a resize) reaches a call that reads a key or opens
# a box that does, except the counted lines of tests/walk-reads-no-key.allow.
# What the walk could not draw is said by the key reader's top instead.
TESTS += tests/check-walk-reads-no-key.sh
# test_xbackbuf runs the owner's sequencing with Xlib replaced by a recorder
# (no display): every release, the new buffer, the carry, every back, the old
# buffer freed; nothing copied while there is no buffer, and nothing copied
# once the connection is gone, including by a remake the loss interrupts.
if HAVE_X11
check_PROGRAMS += test_xbackbuf
TESTS += test_xbackbuf
test_xbackbuf_SOURCES = tests/test_xbackbuf.c we_xbackbuf.c we_grid.c
test_xbackbuf_CFLAGS = $(TEST_CFLAGS) $(X_CFLAGS) $(XFT_CFLAGS) $(NCURSESW_CFLAGS)
endif

# One owner of the X11 input method (we_xim.c): tests/check-x11-input-method.sh
# fails when another file names an Xlib input-method function, or when the
# owner is opened anywhere but at the start of the window (WeXterm.c).  It
# scans sources, so it runs on every build.
TESTS += tests/check-x11-input-method.sh
# test_xim runs the owner with Xlib replaced by a recorder (no display): the
# context exists before the first key, is focused once, a key the method keeps
# gives no text, a lost server gets no request, and a half typed accent is
# dropped by a reset.
if HAVE_X11
check_PROGRAMS += test_xim
TESTS += test_xim
test_xim_SOURCES = tests/test_xim.c we_xim.c we_keymap.c
test_xim_CFLAGS = $(TEST_CFLAGS) $(X_CFLAGS) $(XFT_CFLAGS) $(NCURSESW_CFLAGS)
endif

# test_xcells runs the refresh's cell walk with the renderer, the back buffer
# and Xlib replaced by a recorder (no display): a loss found inside the request
# of one cell ends the row there, on both routes of a refresh, and no request
# follows it.  A check once a row would leave a row of requests on a server
# that is gone, which is the crash tests/x11/test_display_lost.py ends on.
if HAVE_X11
check_PROGRAMS += test_xcells
TESTS += test_xcells

# The order of a held button's end (we_hold.c alone, the display and the paint
# owner played by stubs): the pointer grab is let go only after the release
# was read, which is what delivers a release let go outside the window.
check_PROGRAMS += test_hold
TESTS += test_hold
test_hold_SOURCES = tests/test_hold.c we_hold.c
test_hold_CFLAGS = $(AM_CFLAGS)
test_xcells_SOURCES = tests/test_xcells.c we_xterm.c we_xim.c we_grid.c we_path.c we_fmt.c
test_xcells_CFLAGS = $(AM_CFLAGS)
test_xcells_LDADD = $(X_LIBS) $(XFT_LIBS) $(LIBM)
endif

# Build configurations the default build does not make (an X11 build without
# Xft and Cairo, with and without the Wayland backend): each row is configured,
# built and asked what it contains in a copy of the tree.  Not part of
# `make check`: it nests a whole configure and build, so it is its own target
# and a CI job runs it.
check-build-configs:
	$(SHELL) $(srcdir)/tests/build-config-row.sh --srcdir $(srcdir)
.PHONY: check-build-configs

# The C tests at a long TMPDIR: `make check` once with TMPDIR of 120 bytes and
# once with 300, on a long base made on disk in the build tree.  A test that
# depends on how long its folder's path is passes at a short one and fails
# here.  Not part of `make check`: it runs the whole C suite twice, so it is
# its own target, started by hand when a test helper changes.
# tests/check-test-paths.sh names the sites it can see statically (a socket
# bound by full name, a folder buffer of a number, a bare join).
check-path-lengths:
	+MAKE='$(MAKE)' $(SHELL) $(srcdir)/tests/path-lengths.sh --make '$(MAKE)' 120 300
.PHONY: check-path-lengths

# One owner of how long a test folder's path may be (tests/testdir.h makes the
# folder, joins a name onto it and plants a socket in it): the check fails a
# test that binds a socket by its full path, declares a folder buffer of a
# number, or joins onto the folder with a bare snprintf.
TESTS += tests/check-test-paths.sh
if HAVE_WAYLAND
check_PROGRAMS += test_wlframe
TESTS += test_wlframe
test_wlframe_SOURCES = tests/test_wlframe.c we_wlframe.c we_path.c we_fmt.c \
	we_grid.c we_traceline.c
test_wlframe_CFLAGS = $(TEST_CFLAGS) $(WAYLAND_CFLAGS)
test_wlframe_LDADD = $(WAYLAND_LIBS)

# test_wlsock runs the owner of reading the Wayland socket (we_wlsock.c)
# against a fake compositor on a socket pair: the read order with two
# readers, the end of the connection told after every event before it, the
# reader thread's bound, mask and stop.  Always runs where Wayland is built.
check_PROGRAMS += test_wlsock
TESTS += test_wlsock
test_wlsock_SOURCES = tests/test_wlsock.c we_wlsock.c we_fdloop.c
test_wlsock_CFLAGS = $(TEST_CFLAGS) $(WAYLAND_CFLAGS) -DWPE_WLSOCK_TEST_ENTRY
test_wlsock_LDADD = $(WAYLAND_LIBS) $(PTHREAD_LIBS)

# test_wlim runs the owner of the Wayland input method (we_wlim.c) on a real
# libxkbcommon with a keymap and a Compose file of its own (no compositor, no
# xkb-data): a dead key then a letter gives the accented letter, a sequence
# that does not exist types nothing, a modifier does not cancel, a reset or
# the keyboard leaving drops the half sequence, and with no table the editor's
# own dead key table answers.
check_PROGRAMS += test_wlim
TESTS += test_wlim
test_wlim_SOURCES = tests/test_wlim.c we_wlim.c we_keymap.c
test_wlim_CFLAGS = $(TEST_CFLAGS) $(WAYLAND_CFLAGS) $(NCURSESW_CFLAGS)
test_wlim_LDADD = $(WAYLAND_LIBS) $(NCURSESW_LIBS)
endif

# One owner of the Wayland input method (we_wlim.c):
# tests/check-wayland-input-method.sh fails when another file names a Compose
# function or reads the text of a key, when the owner is called from anywhere
# but the one decoder of a key press, when it is opened anywhere but the
# connect, or when a place that throws keys away or loses the keyboard leaves
# a half typed sequence behind.  It scans sources, so it runs on every build.
TESTS += tests/check-wayland-input-method.sh

# One owner of the keys the Wayland compositor delivered (we_wlkeys.c): a
# queue that grows to a ceiling, so a key typed faster than the editor reads
# it is not lost, and a key refused at the ceiling is counted.
# tests/check-wayland-keys.sh fails when another file reads the queue, when
# the owner's add has a way out that is not the counted refusal, or when the
# queue is read outside the reader's own functions.  test_wlkeys links the
# owner alone (no compositor, always runs) and keeps added == taken + dropped
# + refused + waiting through order, growth, a take from the middle, the
# ceiling and a refused growth.
TESTS += tests/check-wayland-keys.sh
check_PROGRAMS += test_wlkeys
TESTS += test_wlkeys
test_wlkeys_SOURCES = tests/test_wlkeys.c we_wlkeys.c we_testseam.c we_fmt.c
test_wlkeys_CFLAGS = $(TEST_CFLAGS) -DWPE_WLKEYS_TEST_ENTRY

# One owner of how the compositor's scroll events become wheel steps
# (we_wlaxis.c): the events of one scroll are gathered and the steps decided
# at the frame, so a wheel notch is one step however many events it sends and
# a touchpad scroll gives a step for each stretch of travel.  test_wlaxis
# links the owner alone (no compositor, always runs).
check_PROGRAMS += test_wlaxis
TESTS += test_wlaxis
test_wlaxis_SOURCES = tests/test_wlaxis.c we_wlaxis.c
test_wlaxis_CFLAGS = $(TEST_CFLAGS)

# Which window the scrollbar thumb's hit test reads (we_chrome.c alone, the
# window readers and the paint owner played by stubs): the same bottom-to-top
# walk as the paint, whatever order the stack's numbers are in.
if HAVE_CAIRO
check_PROGRAMS += test_chrome_hit
TESTS += test_chrome_hit
test_chrome_hit_SOURCES = tests/test_chrome_hit.c we_chrome.c
test_chrome_hit_CFLAGS = $(AM_CFLAGS)
test_chrome_hit_LDADD = $(CAIRO_LIBS)

# How a graphical cell draws a letter with its marks (we_render_glyphs.h, the
# code both renderers share): two accents leave no ink beside the cell, an
# accent alone is drawn inside its own cell.  No display: a cairo image.
check_PROGRAMS += test_glyph_ink
TESTS += test_glyph_ink
test_glyph_ink_SOURCES = tests/test_glyph_ink.c
test_glyph_ink_CFLAGS = $(AM_CFLAGS)
test_glyph_ink_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_glyph_ink_LDADD = $(CAIRO_LIBS) $(PANGO_LIBS) -lm
endif

# One owner of the seams a test arms through the environment
# (we_testseam.c): XWPE_TEST_FAULT and XWPE_TEST_CRASH are read only there,
# and only when the test harness also sets XWPE_TEST_SEAMS=1, so a stray
# variable in a user's shell does nothing.  tests/check-test-seams.sh fails
# when another file names those variables, when a private test variable is
# added beside them, when a fault has no seam or no row, and when the owner
# parses without an end pointer.  test_testseam links the owner (and we_fmt.c) and
# holds its grammar, its bounds and the answers before and without a guard.
TESTS += tests/check-test-seams.sh
check_PROGRAMS += test_testseam
TESTS += test_testseam
test_testseam_SOURCES = tests/test_testseam.c we_testseam.c we_fmt.c
test_testseam_CFLAGS = $(TEST_CFLAGS)

# One exec site, one close step, one closer: tests/check-child-fds.sh fails
# on an exec outside the owner, on a child start that can skip the step that
# closes what the editor inherited, and on a close_range or closefrom
# outside it.
TESTS += tests/check-child-fds.sh

# What the child may do between the fork and the exec: only what takes no
# lock and allocates nothing (the graphical editor has a font thread whose
# lock a fork can freeze).  tests/check-child-exec.sh compiles we_child.c with
# the build's flags (MAINT_CC, MAINT_FLAGS), follows every symbol reachable
# from wpe_child_exec and fails on any that is not in
# tests/child-exec-safe.allow, with its reason; from wpe_child_led_lead (a
# terminal that outlives its program) tests/child-led-safe.allow adds a few.
TESTS += tests/check-child-exec.sh

# A function nobody calls is said: a merge that loses the only call of one
# leaves the function and no failure.  tests/check-unused-functions.sh compiles
# every source at -O0 with -Wunused-function and fails on each warning.
TESTS += tests/check-unused-functions.sh

# How a program waits for a child: the sync layers and the tests that start
# children wait on the editor's loop (we_fdloop.c), reap through the owner
# (we_child.c) and are bounded by the one hang guard (tests/test_watchdog.h),
# with a deadline on every wait and no second death notice per platform.
# tests/check-child-wait.sh fails on a wait, a reap or an alarm of its own, on
# a pidfd or kqueue, on a test of the owner that does not arm the guard and on
# a sync-layer wait with no deadline; the exceptions that are meant are in
# tests/child-wait.allow, with their reasons.
TESTS += tests/check-child-wait.sh

# What a group leaves running when its leader ends: the owner of children
# (we_child.c) keeps a record of every group it started until a look finds
# nothing of it left.  tests/check-child-rest.sh fails on a slot freed without
# its group's record deciding, a record that leaves the table any other way,
# a signal outside the functions that own one, the old linger names, a field
# the handlers read that is not sig_atomic_t, and a caller that makes the owner
# forget a running child.
TESTS += tests/check-child-rest.sh

# The awk inside the check scripts is linear in the size of the file it
# reads, on every awk: the comments and literals are blanked one line at a
# time by the one blanker, tests/blank-c.awk, and a whole-file walk indexes an
# array of characters.  tests/check-sh-idiom.sh names a character walk over a
# string built across lines, a copy of the rest of it, and a length( in a loop
# condition, in any tests/check-*.sh.  It also names, in the command text the
# tests run (shell, C and Python literals, stand-in scripts, this file), an
# option only GNU has (head -c, sed -i, stat -c, ...): FreeBSD, NetBSD,
# OpenBSD and macOS refuse it.  The table, with the replacement and the
# measurement behind each row, is tests/gnu-tool-options.table.
TESTS += tests/check-sh-idiom.sh

# One owner of the selected entry of a list window (we_listsel.h):
# tests/check-list-entry.sh counts, per function, the indexings of a list's
# names by the highlighted row outside the owner; the file manager's panels
# still doing it are in tests/list-entry.allow, and the counts may only fall.
TESTS += tests/check-list-entry.sh

# One owner of the screen grid's size and of the memory behind it
# (we_grid.c).  test_grid links the owner alone and drives it with a
# recording allocator: the floor and the ceiling, the counts, zeroed planes,
# every refusal leaving the old grid whole, the first take, the same size, the
# size just refused, and a saved rectangle that reaches past every side.
# tests/check-grid-size.sh fails when code outside the owner multiplies the
# two sizes, allocates or frees a plane, or names the owner's object.
check_PROGRAMS += test_grid
TESTS += test_grid tests/check-grid-size.sh
test_grid_SOURCES = tests/test_grid.c we_grid.c
test_grid_CFLAGS = $(TEST_CFLAGS)

# What one character of a row is (we_utf8.h): a letter and the marks after it
# are one cluster of 1 or 2 columns, marks alone are one cluster on a blank,
# a zero-width space is no mark, and the walks forward and backward and the
# floor name the same places on any bytes.  tests/check-cluster.sh fails when
# a function outside the owner decides it again without being listed in
# tests/cluster.allow, which only shrinks.
check_PROGRAMS += test_utf8_cluster
TESTS += test_utf8_cluster tests/check-cluster.sh
# A File Manager file list's rows and names are built together, in one function.
TESTS += tests/check-file-list-owner.sh
test_utf8_cluster_SOURCES = tests/test_utf8_cluster.c
test_utf8_cluster_CFLAGS = $(TEST_CFLAGS)

# The screen cell that holds a letter with its marks (we_grid.c): a letter
# alone is its code point, a letter with marks is a handle into a store that
# only grows, found through a hash, and a saved rectangle gives it back.
# test_grid_cluster links the owner alone, one row to a child process.
check_PROGRAMS += test_grid_cluster
TESTS += test_grid_cluster
test_grid_cluster_SOURCES = tests/test_grid_cluster.c we_grid.c
test_grid_cluster_CFLAGS = $(TEST_CFLAGS)

# The columns of a text row (we_buffer.c): the column of a character and the
# character under a column are one walk read in two directions, so a click,
# Up and Down and the painted cursor all count the cells a tab, a control, a
# wide letter and the marks of a help text take.  test_buffer_cols links the
# owner of the text alone.
check_PROGRAMS += test_buffer_cols
TESTS += test_buffer_cols
test_buffer_cols_SOURCES = tests/test_buffer_cols.c we_buffer.c we_testseam.c we_fmt.c we_winkind.c tests/stub_write_window.c
test_buffer_cols_CFLAGS = $(TEST_CFLAGS)

# One owner of a text that is wider than its cells (we_fit.c): a path keeps
# its file name, then the folders next to it, then its start; a sentence
# keeps the words that must survive; nothing is cut inside a character and a
# file name never reaches the terminal as a control.  test_fit links the
# owner alone, sets a UTF-8 locale first, and reads the case table
# tests/data/path-fit-cases.tsv that tests/test_fit_oracle.py reads too.
check_PROGRAMS += test_fit
TESTS += test_fit
test_fit_SOURCES = tests/test_fit.c tests/linebuf.h we_fit.c we_fit.h we_shown.h we_fmt.c we_utf8.h
test_fit_CFLAGS = $(TEST_CFLAGS)

# The cell rule of the shown form (we_shown.h): a character that reorders the
# text around it is stored in a screen cell as its stand-in.
check_PROGRAMS += test_shown
TESTS += test_shown
test_shown_SOURCES = tests/test_shown.c tests/linebuf.h we_shown.h we_utf8.h
test_shown_CFLAGS = $(TEST_CFLAGS)

# The part of a long text a one-line field shows (we_fieldview.h): a key looks at a field's width, not at the text.
check_PROGRAMS += test_fieldview
TESTS += test_fieldview
test_fieldview_SOURCES = tests/test_fieldview.c tests/linebuf.h we_fieldview.h we_shown.h we_utf8.h
test_fieldview_CFLAGS = $(TEST_CFLAGS)

# One layout path for every box: the layout owner (we_layout.c).
# tests/check-box-layout.sh fails when a box's place is computed outside
# the owner, a display lays the windows out on its own, or a background is
# dropped by hand; what the boxes still to move do is counted in
# tests/box-layout.allow, and the counts may only fall.
TESTS += tests/check-box-layout.sh

# One owner of what a key does: the key table (we_bindings.c).  No other
# file decides an action from a key code or names a key to the user:
# tests/check-keymap.sh scans every we_*.c for key comparisons and key
# names and fails on any that is not in tests/check-keymap.allow, with its
# reason; an allowed line that no longer matches fails too.  And the key
# reference in docs/chapters is the table's own output.
TESTS += tests/check-keymap.sh tests/check-keymap-docs.sh

# A key a document names in a marked form (@kbd{} in a chapter, a backtick in
# a page) is a key of one of the styles, and a menu letter the interface
# chapter gives is a letter of that menu: tests/check-key-docs.sh reads both
# from the table's own dump, proves itself on canaries, and names what it
# cannot list in tests/check-key-docs.allow with the reason.
TESTS += tests/check-key-docs.sh

# Every language the editor compiles with no configuration has its row in the
# README and the manual, with its extensions, and is named in the introduction
# and the man page: tests/check-language-docs.sh reads them from we_prog.c.
TESTS += tests/check-language-docs.sh

# One owner of which numbers are text and which are keys: we_keycode.h.  Every
# key constant lies in the key space, no key number is spelled by hand, and
# no reader folds a key variable with a bare number a typed letter can have;
# tests/check-key-space.sh holds the rules and proves each on a canary.
TESTS += tests/check-key-space.sh

# One owner of the keys a line of the bottom row names: we_rowkey.c.  A click
# on such a key is the key; tests/check-row-keys.sh fails when a line that
# names one is said and the key is not given with it.
TESTS += tests/check-row-keys.sh

# The terminal's keyboard has one reader (e_t_next_byte), one feeder
# (e_t_feed_token), no wait with a number of milliseconds in it and a decoder
# that never reads; tests/check-term-key-reader.sh holds the rules and proves
# each on a canary.
TESTS += tests/check-term-key-reader.sh

# One owner of what a menu shows: the menu table (we_menus.c).  The items are
# built nowhere else, the dropdown engine (we_menue.c) is blind to the key
# style, block mode and editor mode, and the bar is laid out in one place:
# tests/check-menus.sh fails on a site that does otherwise.
TESTS += tests/check-menus.sh

# The window-closed logic has one owner, we_closed.c. The fitness script
# checks the five rules: no ins comparisons outside the owner, the status
# lines are said only by the owner, the symbols live on the owner, every
# user edit command asks first, and the key loop asks exactly once.
TESTS += tests/check-window-closed.sh

# One owner of what the process table says: tests/procinfo.py.  No test file
# builds a ps(1) argument vector of its own; tests/check-test-processes.sh
# fails on one that is not in tests/test-processes.allow, with its pass.  It
# also refuses a Popen outside tests/gui_owner.py, a run without a deadline
# and a copy of the machine's environment.
TESTS += tests/check-test-processes.sh

# One owner of the display state a graphical row starts from:
# tests/display_state.py.  Synthetic input is sent by its door only, and
# a row never starts a display server or compositor of the suite itself;
# tests/check-display-state.sh fails on a site that does otherwise and is
# not counted in tests/display-state.allow, with its pass.
TESTS += tests/check-display-state.sh

# One owner of a core file a test child leaves: a child that dies by a core
# signal on purpose gives up its core file first (test_child_dies_on_purpose
# in tests/test_watchdog.h); tests/check-test-core-exits.sh fails on a C test
# that does not and is not in tests/test-core-exits.allow, with its reason.
TESTS += tests/check-test-core-exits.sh

# One owner of who forks a test process: the main thread (an editor's death
# signal follows the thread that forked it).  tests/check-test-threads.sh
# fails on a test file that starts a session from a thread pool or a thread
# and is not in tests/test-threads.allow.
TESTS += tests/check-test-threads.sh

# A test file defines or imports every name it reads: a line that only one
# system reaches would stop there with NameError and pass everywhere else.
TESTS += tests/check-test-names.sh

# One owner of what a row can run: the tool farm (tests/engine_guard.py), the
# PATH every process of a row gets, made by tests/gui_owner.py.  A program
# that is not in its baseline is not found, so a row never reaches an AI
# engine of the machine.  tests/check-test-real-tools.sh fails on a door
# around it (a program or the editor started outside the owner, the live-only
# opt-out in a file that is not live, an engine named by an absolute path)
# that is not in tests/test-real-tools.allow.
TESTS += tests/check-test-real-tools.sh

# A row that skips for an environment variable has a way to run: a variable
# read in a skip condition is set by a script, a Makefile, a workflow or a
# test, or it is listed in tests/test-skips.allow with the reason.
# tests/check-test-skips.sh plants a skip on an unset variable first.
TESTS += tests/check-test-skips.sh

# One owner of what the host gives a row: tests/host_tools.py.  A probe
# program a row runs cannot die of a refusal (every call that can raise
# OSError sits inside its guard), and a workflow asks the owner for the facts
# instead of a second copy of the question.  tests/check-host-assumptions.sh
# fails on a site that is not in tests/host-assumptions.allow.
TESTS += tests/check-host-assumptions.sh

# One owner of how long a wait lasts: tests/gui_owner.py reads
# XWPE_TEST_WAIT_SCALE and tests/wpe_driver.py turns a row's seconds into a
# deadline (wait_screen, wait_until, wait_deadline).  tests/check-test-waits.sh
# fails on a test file that reads the variable, runs a wait loop of its own, or
# hands the owner a time it has already multiplied by the scale, on the text of
# a program a row runs that sleeps or reads a clock of its own, and on a second
# C reader of the variable: the product's is we_dap_sync.c and the tests' is
# tests/test_watchdog.h.
TESTS += tests/check-test-waits.sh

# A row leaves nothing in TMPDIR: tests/check-test-tmp.sh fails on a pytest row
# that makes a folder with tempfile.mkdtemp or mkstemp and removes nothing in
# the same function (use tmp_path, or a with of TemporaryDirectory).
TESTS += tests/check-test-tmp.sh

# A check finds its files by srcdir and changes only copies it may write, so
# make distcheck (a read-only source folder, an out-of-tree build) passes:
# tests/check-sh-srcdir.sh names a script that copies without tests/workdir.sh
# or takes the folder it runs in for its source folder.
TESTS += tests/check-sh-srcdir.sh

# A C test leaves nothing in TMPDIR either: tests/check-c-test-tmp.sh runs the
# tests that make folders (test_startplan, test_rundir, test_ai_contain) with a
# TMPDIR of its own and fails on anything left in it.  The folder's end is the
# test's own (test_dir_remove_tree in tests/testdir.h).
TESTS += tests/check-c-test-tmp.sh

# One owner reads what a save key wrote: WpeSession.saved_text and save() wait
# until the editor has rewritten the file.  tests/check-saved-text.sh fails on
# a row that reads the file (text() / disk()) after a bare save key.
TESTS += tests/check-saved-text.sh

# A comment of the editor's C sources says what the user gets, in words:
# tests/check-comment-refs.sh fails on a comment that names a finding number,
# a design or review file, a workflow document or a fitness script's rule.
TESTS += tests/check-comment-refs.sh

# One owner of what a character of a word is: wpe_word_at (we_rowfind.c), for
# the word keys, Mark Word, the double click and Whole Words of Find.
# tests/check-word-owner.sh fails on a test of one byte for a letter that
# tests/word-owner.allow does not name with its reason.
TESTS += tests/check-word-owner.sh

# A function of the editor fits on a screen: tests/check-function-length.sh
# finds the functions of each we_*.c over 60 lines and holds each to the
# length written for it in tests/function-length.allow, which only falls.
TESTS += tests/check-function-length.sh

# The host tools the rows need and where the Linux job gets each:
# tests/ci-tools.txt is the one record.  tests/check-ci-tools.sh fails when a
# tool a manifest row declares has no line there, when an installed tool's
# package is not in the workflow's apt-get list, or when the job's
# XWPE_TEST_TOOLS_EXPECTED differs from the tools it installs.  Offline; a
# source tarball without .github is skipped.
TESTS += tests/check-ci-tools.sh

# tests/check-test-paths.sh (listed above) also holds the pytest rules: a
# window title is read by column, a path of N bytes is made by deep_folder, an
# asserted phrase is one of the pane reader's needles (rules P1 to P3, run
# from tests/check_test_paths.py, with their canaries).

# The ncurses pyte suite at a 300 byte temporary folder, the proof that the
# rows above hold.  Not part of `make check`: it is one run of the whole suite
# (an hour), so it is started by hand when a reader or an owner of tests/
# changes.  It names the rows that are red at a long folder for a product
# reason (tests/path-lengths-pyte.sh).
check-path-lengths-pyte:
	$(SHELL) $(srcdir)/tests/path-lengths-pyte.sh --srcdir $(srcdir) --builddir .
.PHONY: check-path-lengths-pyte

# The quick leg of the same lane: only the rows of
# tests/path-length-sentinels.txt, one or more for each way a row came to
# depend on the folder's length, at the same 300 bytes.  A few minutes, so the
# build job of .github/workflows/linux.yml runs it.
check-path-lengths-quick:
	$(SHELL) $(srcdir)/tests/path-lengths-pyte.sh --srcdir $(srcdir) --builddir . --sentinels
.PHONY: check-path-lengths-quick

# The feature macros have one owner, configure (AC_USE_SYSTEM_EXTENSIONS
# writes them into config.h): tests/check-platform.sh fails on a source that
# sets one of its own, and on a test that compiles without config.h's.  The
# same script holds the flag rows: an implicit declaration is an error, the
# -Wno- flags are known to the compiler, nm -u is read in every system's format.
TESTS += tests/check-platform.sh
TESTS += tests/check-gnu-libc.sh

# The macos and macos-gui layers of tests/harness/run.sh never read a skip as
# a pass: tests/check-macos-layer.sh drives them with scratch smokes (a
# planted FAIL line, a smoke that dies, a host that is not a Mac) and reads
# the verdict files.
TESTS += tests/check-macos-layer.sh

# The libx11-compat hooks are weak references that configure tells a Mach-O
# linker to leave unresolved: tests/check-shim-hooks.sh fails on a hook a
# source declares and configure's xwpe_shim_hooks does not name.
TESTS += tests/check-shim-hooks.sh

# A graphical build loads one copy of each library: tests/check-one-x-stack.sh
# fails when libX11, Cairo or a library they share resolves to two files.
TESTS += tests/check-one-x-stack.sh

# configure honours the user's PKG_CONFIG_PATH and keeps a second font stack
# out: tests/check-configure-font-stack.sh runs its decision on stand-in .pc files.
TESTS += tests/check-configure-font-stack.sh
# The sync layers are linked into the tests alone.  tests/check-one-owner.sh reads one object of each, so
# they are asked for by name: a make check with check_PROGRAMS of its own does not build the programs they are from.
CHILD_WAIT_OBJECTS = test_dap-we_dap_sync.$(OBJEXT) test_lsp_doctor-we_lsp_sync.$(OBJEXT) test_bsp_close-we_bsp_sync.$(OBJEXT)
check_DATA = $(CHILD_WAIT_OBJECTS)
# No test's go fetches a module or a toolchain (tests/gui_owner.py says the same to a row's).
AM_TESTS_ENVIRONMENT = GOPROXY=off; export GOPROXY; GOTOOLCHAIN=local; export GOTOOLCHAIN; \
  NM='$(NM)'; export NM; \
  CC='$(CC)'; export CC; NCURSESW_CFLAGS='$(NCURSESW_CFLAGS)'; export NCURSESW_CFLAGS; \
  KEYMAP_TEXI='$(top_builddir)/tools/keymap-texi$(EXEEXT)'; export KEYMAP_TEXI; \
  ONE_OWNER_OBJECTS='$(we_OBJECTS)'; export ONE_OWNER_OBJECTS; \
  WINDOW_CLOSED_OBJECTS='$(we_OBJECTS)'; export WINDOW_CLOSED_OBJECTS; \
  CHILD_WAIT_OBJECTS='$(CHILD_WAIT_OBJECTS)'; export CHILD_WAIT_OBJECTS; \
  MAINT_CC='$(CC)'; export MAINT_CC; \
  MAINT_FLAGS='$(DEFS) $(DEFAULT_INCLUDES) -I$(srcdir) $(AM_CPPFLAGS) $(CPPFLAGS) $(AM_CFLAGS) $(CFLAGS)'; export MAINT_FLAGS; \
  MAINT_SOURCES='$(we_SOURCES)'; export MAINT_SOURCES; \
  WPE_BUILD_BINARY='$(top_builddir)/we$(EXEEXT)'; export WPE_BUILD_BINARY; \
  WPE_FEATURE_SOURCES='with-x:$(X11_SOURCES);cairo:$(CAIRO_SOURCES);with-gpm:$(GPM_SOURCES);libvterm:$(VTERM_SOURCES);with-wayland:$(WAYLAND_SOURCES);enable-ai:$(AI_SOURCES);enable-ai-agent-host:$(AI_HOST_SOURCES)'; export WPE_FEATURE_SOURCES; \
  WPE_FEATURE_TESTS='enable-ai:$(AI_TESTS);enable-ai-tls:$(AI_TLS_CHECK)'; export WPE_FEATURE_TESTS; \
  XWPE_STRIP_CACHE='$(abs_builddir)/tests/.strip-cache'; export XWPE_STRIP_CACHE;

# tests/strip-cache.sh blanks each source once for every check of a make check, in this folder;
# a check run alone keeps its own in its work folder.
TESTS += tests/check-strip-cache.sh

# --- AI assistant unit tests (only when --enable-ai) ---
# WPE_AI comes from config.h (the build is configured --enable-ai here).  The
# framer test links AITLS_LIBS so it still links when the build also enabled TLS
# (the TLS code is then compiled in, though these tests exercise only the plain
# framer/diff); AITLS_LIBS is empty when --enable-ai-tls was not given.  The
# HTTP test also drives a GET on the editor's loop (we_fdloop.c) against a
# local socket; we_ai_http_sync.c, the waiting calls a test needs, is linked
# into the tests only, never into the editor.
if WPE_AI
check_PROGRAMS += $(AI_TESTS)
TESTS += $(AI_TESTS)
test_ai_path_SOURCES = tests/test_ai_path.c we_testseam.c we_ai_path.c we_runmark.c we_read.c we_seen.c we_places.c we_path.c we_fmt.c
test_ai_path_CFLAGS = $(TEST_CFLAGS)
# The same paths on a system that takes 1024 bytes: the test reads we_path.c
# and we_ai_path.c into itself with that limit, so neither is linked.
test_ai_path_limit_SOURCES = tests/test_ai_path_limit.c we_testseam.c we_runmark.c we_read.c we_seen.c we_places.c we_fmt.c
test_ai_path_limit_CFLAGS = $(TEST_CFLAGS)
EXTRA_test_ai_path_limit_DEPENDENCIES = $(srcdir)/we_path.c $(srcdir)/we_ai_path.c
test_ai_scope_SOURCES = tests/test_ai_scope.c we_testseam.c we_ai_path.c we_runmark.c we_read.c we_seen.c we_places.c we_path.c we_fmt.c
test_ai_scope_CFLAGS = $(TEST_CFLAGS)
# A pipe where a cloned folder keeps what the assistant's layer reads (the git
# config, "commondir", a build server's connection file) does not stop the
# editor: the reads go through the read owner (we_read.c).
test_ai_read_waits_SOURCES = tests/test_ai_read_waits.c we_testseam.c we_ai_path.c we_runmark.c we_places.c we_path.c we_read.c we_seen.c we_bsp.c we_sessend.c we_bsp_sync.c we_child.c we_procid.c we_debreq.c we_dap_proto.c we_fdloop.c we_startplan.c we_startcmd.c we_fmt.c
test_ai_read_waits_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_read_waits_LDADD = $(JSONC_LIBS) $(UTIL_LIBS)
# A folder swapped for a link while the scope scan runs is not entered: the
# linker's --wrap puts a swap around the scan's look at an entry.  Without a
# linker that has --wrap (Apple's ld) the row is reported as SKIP.
test_ai_scan_swap_SOURCES = tests/test_ai_scan_swap.c we_testseam.c we_ai_path.c we_runmark.c we_places.c we_path.c we_read.c we_seen.c we_fmt.c
test_ai_scan_swap_CFLAGS = $(TEST_CFLAGS)
if HAVE_LD_WRAP
test_ai_scan_swap_CFLAGS += -DWPE_TEST_LD_WRAP=1
test_ai_scan_swap_LDFLAGS = -Wl,--wrap=wpe_read_entry_kind
endif
# The checkpoint's record (we_ai_ckrec.c): every state of a path at the two
# moments against the verdict the judge gives, a renamed file or folder, a bound
# on either side, a folder nobody may read, and the words of every verdict and
# note, each on a real folder the test makes.
test_ai_ckrec_SOURCES = tests/test_ai_ckrec.c tests/seam_arm.h we_testseam.c tests/testdir.h tests/seen_rows.h tests/dot_name_cases.h we_ai_ckrec.c we_ai_lines.c we_ai_ownnames.c we_ai_path.c we_runmark.c we_read.c we_seen.c we_places.c we_path.c we_fmt.c
test_ai_ckrec_CFLAGS = $(TEST_CFLAGS)
# The file that stands on disk while the assistant's run is open (we_ai_openrun.c): what is written reads
# back the same, a file that is cut at any byte or written by somebody else is told apart, and a text is the
# run's by its digest alone.
check_PROGRAMS += test_ai_openrun
TESTS += test_ai_openrun
test_ai_openrun_SOURCES = tests/test_ai_openrun.c tests/linebuf.h we_testseam.c we_runhash.c we_ai_openrun.c we_ai_gone.c we_ai_ckrec.c we_ai_lines.c we_ai_ownnames.c we_ai_path.c we_runmark.c we_read.c we_seen.c we_places.c we_path.c we_fmt.c
test_ai_openrun_CFLAGS = $(TEST_CFLAGS)
# How long a checkpoint's folder lives (we_ai_ckfolder.c): its record, the sweep at a start and the
# removal, on real folders the test makes below a state folder of its own.
check_PROGRAMS += test_ai_ckfolder
TESTS += test_ai_ckfolder
test_ai_ckfolder_SOURCES = tests/test_ai_ckfolder.c tests/seam_arm.h tests/testdir.h we_testseam.c we_ai_ckfolder.c we_journal.c we_procid.c we_treedrop.c we_write.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_runhash.c
test_ai_ckfolder_CFLAGS = $(TEST_CFLAGS)
test_ai_ckfolder_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_ai_ckfolder_LDADD = $(UTIL_LIBS)
# The list of a review that was not answered (we_ai_kept.c): what is written reads back the same,
# names of any bytes included, and a text that is cut, changed or of another version is no list.
check_PROGRAMS += test_ai_kept
TESTS += test_ai_kept
test_ai_kept_SOURCES = tests/test_ai_kept.c tests/linebuf.h we_ai_kept.c we_fmt.c
test_ai_kept_CFLAGS = $(TEST_CFLAGS)
# The permission bits the checkpoint saw on the files git tracks (we_ai_bits.c): each file has its own back.
check_PROGRAMS += test_ai_bits
TESTS += test_ai_bits
test_ai_bits_SOURCES = tests/test_ai_bits.c tests/linebuf.h we_testseam.c we_ai_bits.c we_ai_lines.c we_seen.c we_read.c we_places.c we_path.c we_fmt.c
test_ai_bits_CFLAGS = $(TEST_CFLAGS)
# The folders a revert opened for itself (we_ai_ways.c): each gets the bits it is owed, by this editor or the next.
check_PROGRAMS += test_ai_ways
TESTS += test_ai_ways
test_ai_ways_SOURCES = tests/test_ai_ways.c tests/linebuf.h we_testseam.c we_ai_ways.c we_ai_lines.c we_seen.c we_read.c we_places.c we_path.c we_fmt.c
test_ai_ways_CFLAGS = $(TEST_CFLAGS)
# What changed between two turns of a hosted engine (we_ai_rest.c): made, written, removed, put back, and the line.
check_PROGRAMS += test_ai_rest
TESTS += test_ai_rest
test_ai_rest_SOURCES = tests/test_ai_rest.c tests/linebuf.h tests/testdir.h we_testseam.c we_ai_rest.c we_seen.c we_fmt.c
test_ai_rest_CFLAGS = $(TEST_CFLAGS)
# How many projects the next start of git asks about (we_ai_pace.c): quick, busy and slow machines, and a grid of them.
check_PROGRAMS += test_ai_pace
TESTS += test_ai_pace
test_ai_pace_SOURCES = tests/test_ai_pace.c tests/linebuf.h we_ai_pace.c
test_ai_pace_CFLAGS = $(TEST_CFLAGS)
# What a key does at a question (we_askkey.c): every state, key and fact.
check_PROGRAMS += test_askkey
TESTS += test_askkey
test_askkey_SOURCES = tests/test_askkey.c tests/linebuf.h we_askkey.c
test_askkey_CFLAGS = $(TEST_CFLAGS)
# Where the answers of a question written as text can be clicked (we_asktext.c).
check_PROGRAMS += test_asktext
TESTS += test_asktext
test_asktext_SOURCES = tests/test_asktext.c tests/linebuf.h we_asktext.c we_askkey.c
test_asktext_CFLAGS = $(AM_CFLAGS)
# The owner's name battery: every spelling at two depths, with and without a
# repository, and the exact paths the editor registered as its own.
test_ai_ownnames_SOURCES = tests/test_ai_ownnames.c tests/testdir.h tests/dot_name_cases.h we_ai_ownnames.c we_path.c we_fmt.c
test_ai_ownnames_CFLAGS = $(TEST_CFLAGS)
# How the assistant's children are held (we_contain.c): the environment each
# profile gives its child, the PATH and the program resolved in the parent,
# the limits and the report, and, through the owner of children (we_child.c,
# with the refusal of an assistant start that names no profile on), what a
# started child really gets.  It also links the helper's lock owner (we_contain_lock.c),
# for the rows that show a rule is made on the folder the helper compared.
test_ai_contain_SOURCES = tests/test_ai_contain.c we_ai_gone.c tests/nnp_expect.h we_ai_path.c we_optkeys.c we_contain.c we_contain_hold.c we_netroutes.c we_ai_egress.c we_treedrop.c we_gitscan.c we_githolder.c we_homehold.c we_gitwatch.c we_journal.c we_procid.c we_ai_ownnames.c we_gitfacts.c we_runmark.c we_runhash.c we_write.c we_fileop.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_testseam.c we_contain_lock.c
# main calls about two hundred row functions once each, so an optimising compiler folds them all into main,
# and with -g its variable tracking of that one function needed more than the 1.5 GB of data OpenBSD gives a
# user (clang: "LLVM ERROR: out of memory").  No inlining of functions keeps each row its own function.
test_ai_contain_CFLAGS = $(TEST_CFLAGS) -fno-inline-functions
test_ai_contain_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_ai_contain_LDADD = $(UTIL_LIBS) $(PTHREAD_LIBS)
# The command line of xwpe-contain (we_contain_face.c): read strictly, nothing started.
# The test includes we_contain_face.c itself (it hooks the face's two sleeps), so it is not listed.
test_ai_contain_face_SOURCES = tests/test_ai_contain_face.c we_ai_gone.c we_ai_path.c we_contain_face_hooks.c we_contain.c we_contain_hold.c we_netroutes.c we_ai_egress.c we_treedrop.c we_gitscan.c we_githolder.c we_homehold.c we_gitwatch.c we_journal.c we_procid.c we_ai_ownnames.c we_gitfacts.c we_runmark.c we_runhash.c we_write.c we_fileop.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_testseam.c
test_ai_contain_face_CFLAGS = $(TEST_CFLAGS)
test_ai_contain_face_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_ai_contain_face_LDADD = $(UTIL_LIBS) $(PTHREAD_LIBS)
# The seeded fuzz of the pin: a place of the sandbox swapped for a link between the plan and the
# bind never widens the view (the real bubblewrap and the real helper).
test_ai_contain_pin_fuzz_SOURCES = tests/test_ai_contain_pin_fuzz.c we_ai_gone.c we_ai_path.c we_optkeys.c we_contain.c we_contain_hold.c we_netroutes.c we_ai_egress.c we_treedrop.c we_gitscan.c we_githolder.c we_homehold.c we_gitwatch.c we_journal.c we_procid.c we_ai_ownnames.c we_gitfacts.c we_runmark.c we_runhash.c we_write.c we_fileop.c we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_testseam.c
test_ai_contain_pin_fuzz_CFLAGS = $(TEST_CFLAGS)
test_ai_contain_pin_fuzz_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
test_ai_contain_pin_fuzz_LDADD = $(UTIL_LIBS) $(PTHREAD_LIBS)
# What a saved conversation may hold (we_ai_session.c): the resume id's shape
# and the judge of a conversation file, with json-c and nothing of the editor.
test_ai_session_SOURCES = tests/test_ai_session.c we_ai_session.c
test_ai_session_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_session_LDADD = $(JSONC_LIBS)
# The record's rules (we_ai_record.c): every run of events of two editors on one file, joined in every order.
test_ai_record_SOURCES = tests/test_ai_record.c we_ai_record.c we_fmt.c
test_ai_record_CFLAGS = $(TEST_CFLAGS)
# The HTTP client (we_ai_http.c) and the egress filter's endpoint judge
# (we_ai_egress.c), which read an endpoint's authority with one reader
# (we_ai_authority.h): a row holds both to one host and one port.  The
# getaddrinfo hook answers one name with no address (tests/interpose.h).
test_ai_http_SOURCES = tests/test_ai_http.c we_ai_http.c we_ai_http_sync.c we_ai_egress.c we_fdloop.c we_fmt.c
test_ai_http_CFLAGS = $(TEST_CFLAGS) $(AITLS_CFLAGS)
test_ai_http_LDADD = $(AITLS_LIBS) $(PTHREAD_LIBS)
test_ai_http_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
# The egress proxy (we_ai_egress.c) on the editor's own loop, against sockets of
# its own on 127.0.0.1; nothing leaves the machine.  Its getaddrinfo hook reads
# the signal mask of the resolver's thread (tests/interpose.h).
test_ai_egress_SOURCES = tests/test_ai_egress.c we_ai_egress.c we_fdloop.c we_fmt.c
test_ai_egress_CFLAGS = $(TEST_CFLAGS)
test_ai_egress_LDADD = $(PTHREAD_LIBS)
test_ai_egress_LDFLAGS = $(TEST_EXPORT_DYNAMIC)
# The same proxy against hostile input: its parser on every prefix, mutation and random
# byte string (each in a buffer of its own exact size), its list and address judges, and
# a live proxy under garbage and requests dribbled a byte at a time.
test_ai_egress_fuzz_SOURCES = tests/test_ai_egress_fuzz.c we_ai_egress.c we_fdloop.c we_fmt.c
test_ai_egress_fuzz_CFLAGS = $(TEST_CFLAGS)
test_ai_egress_fuzz_LDADD = $(PTHREAD_LIBS)
# The Ollama filter's request reader and endpoint judge against hostile input, in buffers of
# their exact size, with an oracle of the design's rules written apart from the filter.
test_ai_ollama_fuzz_SOURCES = tests/test_ai_ollama_fuzz.c we_ai_egress.c we_fdloop.c we_fmt.c
test_ai_ollama_fuzz_CFLAGS = $(TEST_CFLAGS)
test_ai_ollama_fuzz_LDADD = $(PTHREAD_LIBS)
test_ai_taint_SOURCES = tests/test_ai_taint.c we_ai_taint.c we_fmt.c we_read.c we_seen.c we_places.c we_path.c we_testseam.c
test_ai_taint_CFLAGS = $(TEST_CFLAGS)
test_ai_gitacts_SOURCES = tests/test_ai_gitacts.c we_gitacts.c we_fmt.c we_testseam.c
test_ai_gitacts_CFLAGS = $(TEST_CFLAGS)
test_ai_gitset_SOURCES = tests/test_ai_gitset.c we_gitset.c we_gitscan.c we_ai_ownnames.c we_places.c we_path.c we_read.c we_seen.c we_fmt.c we_testseam.c
test_ai_gitset_CFLAGS = $(TEST_CFLAGS)
test_ai_gitdoor_SOURCES = tests/test_ai_gitdoor.c we_gitdoor.c
test_ai_gitdoor_CFLAGS = $(TEST_CFLAGS)
test_ai_diff_SOURCES = tests/test_ai_diff.c we_ai_diff.c we_testseam.c we_fmt.c
test_ai_diff_CFLAGS = $(TEST_CFLAGS)
# Which key may go to which server (we_ai_conn.c), the whole table of the rule.
test_ai_conn_SOURCES = tests/test_ai_conn.c we_ai_conn.c we_ai_http.c we_ai_egress.c we_fdloop.c we_fmt.c
test_ai_conn_CFLAGS = $(test_ai_http_CFLAGS)
test_ai_conn_LDADD = $(test_ai_http_LDADD)
test_ai_opgen_SOURCES = tests/test_ai_opgen.c we_ai_opgen.h
test_ai_opgen_CFLAGS = $(TEST_CFLAGS)
test_ai_box_SOURCES = tests/test_ai_box.c we_ai_box.c we_ai_box.h we_fit.c we_fit.h we_fmt.c we_shown.h we_utf8.h
test_ai_box_CFLAGS = $(TEST_CFLAGS)
# How a tool step ended (we_ai_step.h): asks for -O2, because the shape it
# guards is the optimised one (the builder's own CFLAGS come after and win);
# it links nothing of the editor.
test_ai_tool_step_SOURCES = tests/test_ai_tool_step.c we_ai_step.h
test_ai_tool_step_CFLAGS = $(TEST_CFLAGS) -O2
# The owner of a model's tool line (we_ai_toolcall.c): the take at every size
# around the old and the new bound, the shapes of a line, the refusal words.
# The second build lowers the bound with -D so the refusal is reached with a
# short text.  Without a linker that has --wrap (Apple's ld) the no-memory
# row is reported as SKIP.
test_ai_toolcall_SOURCES = tests/test_ai_toolcall.c we_ai_toolcall.c we_fmt.c
test_ai_toolcall_CFLAGS = $(TEST_CFLAGS)
if HAVE_LD_WRAP
test_ai_toolcall_CFLAGS += -DWPE_TEST_LD_WRAP=1
test_ai_toolcall_LDFLAGS = -Wl,--wrap=malloc
endif
test_ai_toolcall_low_SOURCES = tests/test_ai_toolcall.c we_ai_toolcall.c we_fmt.c
test_ai_toolcall_low_CFLAGS = $(TEST_CFLAGS) -DWPE_TOOL_LINE_MAX=64
# The tools as the servers' JSON names them (we_ai_toolwire.c): the table's
# schema, a call read strictly, the pieces of a streamed call joined by index,
# the messages of a history.  json-c and the owner of the call, nothing else.
test_ai_toolwire_SOURCES = tests/test_ai_toolwire.c we_ai_toolwire.c we_ai_toolcall.c we_fmt.c
test_ai_toolwire_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_toolwire_LDADD = $(JSONC_LIBS)
# The window's budget, the fold's plan and the ledger (we_ai_budget.c): the
# arithmetic at its bounds, which exchanges a fold takes and which it never
# does, and the ledger's size.
test_ai_budget_SOURCES = tests/test_ai_budget.c we_ai_budget.c we_ai_toolcall.c we_fmt.c
test_ai_budget_CFLAGS = $(TEST_CFLAGS)
# What a server says about a reply (we_ai_usage.c): the whole prompt in tokens
# for each backend's style of counting, with and without a cache read.
test_ai_usage_SOURCES = tests/test_ai_usage.c we_ai_usage.c we_ai_toolwire.c we_ai_toolcall.c we_fmt.c
test_ai_usage_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_usage_LDADD = $(JSONC_LIBS)
# The loop detector (we_ai_loop.c): a repeated read is skipped, a command is
# not, a write or a command makes a read new again, when a run is stuck, and
# the reading nudge.
test_ai_loop_SOURCES = tests/test_ai_loop.c we_ai_loop.c
test_ai_loop_CFLAGS = $(TEST_CFLAGS)
# What the editor says while it waits for a model (we_ai_live.c): the verdict
# of the server's list of loaded models, the moment the notice comes, the
# learned prompt speed and the words, from plain numbers.
test_ai_live_SOURCES = tests/test_ai_live.c we_ai_live.c we_fmt.c
test_ai_live_CFLAGS = $(TEST_CFLAGS) $(JSONC_CFLAGS)
test_ai_live_LDADD = $(JSONC_LIBS)
# How a file or a kept result is cut into the numbered lines the model asked
# for (we_ai_toolread.c): the range words, the default window, the notes.
test_ai_toolread_SOURCES = tests/test_ai_toolread.c we_ai_toolread.c we_fmt.c
test_ai_toolread_CFLAGS = $(TEST_CFLAGS)
# The quoter's heap face (we_ai_quote.c) against /bin/sh itself.
test_ai_shell_quote_SOURCES = tests/test_ai_shell_quote.c we_ai_quote.c
test_ai_shell_quote_CFLAGS = $(TEST_CFLAGS)
# Live TLS smoke: built with the TLS backend but kept out of TESTS (it needs the
# network); run by hand, e.g. ./test_ai_tls_live https://api.github.com /zen
if WPE_AI_TLS
check_PROGRAMS += $(AI_TLS_CHECK)
test_ai_tls_live_SOURCES = tests/test_ai_tls_live.c we_ai_http.c we_ai_http_sync.c we_fdloop.c we_fmt.c
test_ai_tls_live_CFLAGS = $(TEST_CFLAGS) $(AITLS_CFLAGS)
test_ai_tls_live_LDADD = $(AITLS_LIBS)
endif
endif

# --- Extra files for distribution ---
EXTRA_DIST = \
  install.sh \
  contrib/xwpe-env \
  contrib/setup.sh \
  contrib/bsd-test/README.md \
  contrib/bsd-test/ci-run.sh \
  contrib/bsd-test/rows-side-by-side.sh \
  contrib/bsd-test/sgr_mouse_probe.c \
  contrib/bsd-test/freebsd/Vagrantfile \
  contrib/bsd-test/freebsd/provision.sh \
  contrib/bsd-test/openbsd/Vagrantfile \
  contrib/bsd-test/openbsd/provision.sh \
  contrib/bsd-test/netbsd/Vagrantfile \
  contrib/bsd-test/netbsd/provision.sh \
  help.xwpe_eng \
  help.key_eng \
  syntax_def \
  xwpe.1_eng \
  xwpe.desktop \
  io.codeberg.mendezr.xwpe.metainfo.xml \
  xwpe.spec \
  icons/xwpe.svg \
  icons/xwpe-small.svg \
  icons/xwpe_icon_data.h \
  xwpe-1.5.31.lsm \
  xwpe-conf.patch \
  README.md \
  CHANGELOG \
  old/README.payne-2006 \
  old/we.help_gr \
  old/we_djgpp.c \
  old/xwpe.1_gr \
  tests/README.md \
  tests/run-tests.sh \
  tests/test_rowroom.c \
  tests/test_max_columns_cells.py \
  tests/check-one-owner.sh \
  tests/one-owner.allow \
  tests/check-maintainability.sh \
  tests/maintainability.py \
  tests/maintainability.allow \
  tests/frames_compare.py \
  tests/pixel_bars.py \
  tests/with-deadline.sh \
  tests/bsd-known-failures.sh \
  tests/check-bsd-known-failures.sh \
  tests/check-mode-premise.sh \
  tests/mode_premise.py \
  tests/seen_reuse.py \
  tests/seen_premise.py \
  tests/check-with-deadline.sh \
  tests/check-rows-side-by-side.sh \
  tests/test_watchdog.h \
  tests/test_scala_daemon.h \
  tests/test_tool_say.h \
  tests/test_tool_say.c \
  tests/test_loop_until.h \
  tests/child_state.h \
  tests/test_child_state.c \
  tests/check-child-state.sh \
  tests/check_child_state.py \
  tests/check-seen-rows.sh \
  tests/check-window-life.sh \
  tests/window-life-flow.awk \
  tests/interpose.h \
  tests/linebuf.h \
  tests/sanitizer_defaults.c \
  tests/test_interpose.c \
  tests/check-interpose.sh \
  tests/check-start-plan.sh \
  tests/start-plan.allow \
  tests/check-question-typeahead.sh \
  tests/question-typeahead.allow \
  tests/check-callback-paints.sh \
  tests/check-own-headers.sh \
  tests/check-name-service.sh \
  tests/check-ai-question-net.sh \
  tests/ai-question-net.allow \
  tests/check-assistant-focus.sh \
  tests/check-engine-start.sh \
  tests/assistant-focus.allow \
  tests/callback-paints.allow \
  tests/check-path-fit.sh \
  tests/path-fit.allow \
  tests/check-shell-quote.sh \
  tests/check-terminal-shell.sh \
  tests/check-ci-versions.sh \
  tests/ci-versions.txt \
  tests/check-contain-sites.sh \
  tests/check-contain-env-names.sh \
  tests/check-git-question.sh \
  tests/check-git-question.allow \
  tests/check-host-write-act.sh \
  tests/git_questions.py \
  tests/test_ai_git_question.py \
  tests/test_ai_git_question_write.py \
  tests/check-contain-words.sh \
  tests/check-contain-names.sh \
  tests/check-contain-lock.sh \
  tests/check-contain-face.sh \
  tests/test_ai_contain_face.py \
  tests/check-contain-floor.sh \
  tests/contain_lock_probe.py \
  tests/contain_floor_probe.py \
  tests/test_ai_contain_signing_program.py \
  tests/test_ai_contain_stage2.py \
  tests/test_ai_contain_stage2_editor.py \
  tests/test_ai_contain_floor.py \
  tests/test_ai_contain_floor_review.py \
  tests/test_ai_contain_words.py \
  tests/test_ai_contain_caches.py \
  tests/test_ai_contain_tool_caches.py \
  tests/test_ai_contain_session_caches.py \
  tests/test_ai_contain_session_caches_starts.py \
  tests/test_ai_contain_tool_caches_edges.py \
  tests/test_ai_contain_hooks_own.py \
  tests/test_ai_yes_covers.py \
  tests/test_ai_contain_names.py \
  tests/test_ai_contain_lookups.py \
  tests/test_ai_contain_identity.py \
  tests/test_ai_contain_user_filter.py \
  tests/test_ai_contain_engine_home.py \
  tests/test_ai_host_outside_write.py \
  tests/test_ai_contain_host_home.py \
  tests/test_ai_contain_host_git_held.py \
  tests/test_ai_git_asked.py \
  tests/test_ai_git_attacked.py \
  tests/test_ai_git_box.py \
  tests/test_ai_git_ordinary.py \
  tests/test_ai_git_door.py \
  tests/test_ai_git_everyday.py \
  tests/test_ai_git_front.py \
  tests/test_ai_git_hands.py \
  tests/test_ai_git_lock.py \
  tests/test_ai_git_after_no.py \
  tests/test_ai_contain_host_names.py \
  tests/test_ai_contain_host_script.py \
  tests/test_ai_contain_host_note.py \
  tests/stub_resolver.py \
  tests/stub_net.py \
  tests/peer_server.py \
  tests/net_probe.py \
  tests/hosted_net_support.py \
  tests/test_ai_hosted_net.py \
  tests/test_ai_hosted_net_table.py \
  tests/test_ai_hosted_net_options.py \
  tests/check-hosted-net.sh \
  tests/hosted-net.red \
  tests/check-ai-tool-step.sh \
  tests/ai-tool-step.allow \
  tests/test_ai_tool_step.c \
  tests/check-toolcall-owner.sh \
  tests/toolcall-owner.allow \
  tests/test_ai_toolcall.c \
  tests/test_ai_toolwire.c \
  tests/test_ai_toolread.c \
  tests/test_ai_budget.c \
  tests/test_ai_loop.c \
  tests/test_ai_live.c \
  tests/test_ai_waiting_notice.py \
  tests/test_ai_stall_keys.py \
  tests/test_ai_host_quiet.py \
  tests/check-ai-liveness.sh \
  tests/test_ai_shell_quote.c \
  tests/test_ai_tool_line.py \
  tests/test_ai_tool_step.py \
  tests/test_ai_host_init.py \
  tests/test_ai_provenance.py \
  tests/tool_result.py \
  tests/check-line-ends.sh \
  tests/line-ends.allow \
  tests/check-syntax-row.sh \
  tests/syntax-row.allow \
  tests/test_lineend.c \
  tests/check-platform.sh \
  tests/check-gnu-libc.sh \
  tests/check-macos-layer.sh \
  tests/check-shim-hooks.sh \
  tests/check-one-x-stack.sh \
  tests/check-configure-font-stack.sh \
  tests/macos_gui_smoke.py \
  tests/objsyms.sh \
  tests/compiler.sh \
  tests/workdir.sh \
  tests/check-test-paths.sh \
  tests/path-lengths.sh \
  tests/nm-undefined.sh \
  tests/build-config.sh \
  tests/check-build-config.sh \
  tests/check-window-kind.sh \
  we_ai_agent.c \
  tests/check-write-owner.sh \
  tests/check-editor-tmpdir.sh \
  tests/check-read-owner.sh \
  tests/read-owner.allow \
  tests/check-pointer-hold.sh \
  tests/pointer-hold.allow \
  tests/check-checkpoint-record.sh \
  tests/checkpoint-record.allow \
  tests/test_ai_ckrec.c \
  tests/test_ai_ckfolder.c \
  tests/test_ai_kept.c \
  tests/test_ai_bits.c \
  tests/test_ai_revert_bits.py \
  tests/test_ai_revert_trees.py \
  tests/test_ai_revert_basket.py \
  tests/test_ai_revert_full_disk.py \
  tests/test_ai_openrun.c \
  tests/test_ai_open_run.py \
  tests/test_ai_commit_killed.py \
  tests/test_ai_commit_box.py \
  tests/test_ai_reply_question.py \
  tests/test_ai_question_no_window.py \
  tests/test_ai_open_run_after.py \
  tests/test_ai_open_run_dated.py \
  tests/test_ai_open_run_gone.py \
  tests/test_askkey.c \
  tests/test_asktext.c \
  tests/test_ai_question_beside.py \
  tests/test_ai_review_kept.py \
  tests/test_ai_quit_at_work.py \
  tests/test_ai_review_unread.py \
  tests/test_ai_review_asked_task.py \
  tests/test_ai_review_engine_writes.py \
  tests/test_ai_revert_way_back.py \
  tests/test_ai_revert_killed.py \
  tests/test_ai_revert_links.py \
  tests/test_ai_revert_one_name.py \
  tests/byte_wchar_shim.c \
  tests/held_output_shim.c \
  tests/kill_step_shim.c \
  tests/test_ai_between_turns.py \
  tests/test_ai_review_list.py \
  tests/x11/test_ai_review_list.py \
  tests/wayland/test_ai_review_list.py \
  tests/test_row_keys.py \
  tests/test_row_keys_again.py \
  tests/x11/test_row_keys.py \
  tests/wayland/test_row_keys.py \
  tests/test_ai_opgen.c \
  tests/test_ai_ownnames.c \
  tests/dot_name_cases.h \
  tests/test_ai_box.c \
  tests/test_journal.c \
  tests/test_ai_instr.c \
  tests/test_ai_hostinit.c \
  tests/test_procid.c \
  tests/procid_expect.h \
  tests/nnp_expect.h \
  tests/test_rundir.c \
  tests/test_treedrop.c \
  tests/test_ai_contain_d185.py \
  tests/test_ai_contain_d185_commit.py \
  tests/test_ai_contain_d185_apply.py \
  tests/test_ai_contain_d185_owntrace.py \
  tests/test_ai_contain_d185_box.py \
  tests/test_ai_contain_d185_box_callers.py \
  tests/test_ai_changeset_nocopy.py \
  tests/test_ai_changeset_door.py \
  tests/test_ai_ckrec_restore_text.py \
  tests/test_ai_door_facts.py \
  tests/test_ai_bak_owner.py \
  tests/test_ai_changeset_hosted.py \
  tests/test_ai_steps_at_turn.py \
  tests/test_ai_changeset_record.py \
  tests/test_read_owner.c \
  tests/test_read_waits.py \
  tests/test_read_waits_plain.py \
  tests/test_ai_read_waits.c \
  tests/test_ai_scan_swap.c \
  tests/test_ai_read_owner.py \
  tests/test_ai_read_tools.py \
  tests/test_ai_place_held.py \
  tests/test_ai_reply_end.py \
  tests/test_ai_tool_line_shown.py \
  tests/test_ai_record_forged.py \
  tests/test_ai_foreign_rows.py \
  tests/check-brk-bounds.sh \
  tests/row-reads.allow \
  tests/test_rowread.c \
  tests/test_thumb.c \
  tests/test_page.c \
  tests/test_click_time.c \
  tests/test_page_keys.py \
  tests/test_row_readers.py \
  tests/test_help_paint.py \
  tests/help_pages.py \
  tests/test_help_check.py \
  tests/test_error_search_text.py \
  tests/x11/test_help_paint.py \
  tests/wayland/test_help_paint.py \
  tests/write-owner.allow \
  tests/test_write_owner.c \
  tests/test_endwork.c \
  tests/test_editor_end_evidence.py \
  tests/test_editor_end.py \
  tests/x11/test_editor_end_evidence.py \
  tests/x11/test_close_request.py \
  tests/wayland/test_close_request.py \
  tests/x11/test_close_request_save_as.py \
  tests/wayland/test_close_request_save_as.py \
  tests/x11/test_editor_end.py \
  tests/test_dialog_focus.py \
  tests/test_editor_end_changed.py \
  tests/test_rescue_copies.py \
  tests/test_end_in_a_save.py \
  tests/test_end_during_keys.py \
  tests/test_two_end_signals.py \
  tests/x11/test_two_end_signals.py \
  tests/wayland/test_two_end_signals.py \
  tests/x11/test_end_during_keys.py \
  tests/wayland/test_end_during_keys.py \
  tests/test_bak_stem.py \
  tests/test_field_resize.py \
  tests/x11/test_dialog_moved_restores.py \
  tests/x11/test_dialog_move_one_flush.py \
  tests/x11/test_dialog_drag_one_flush.py \
  tests/x11/test_dialog_prefix_overwrite.py \
  tests/x11/test_field_resize.py \
  tests/test_ai_session.c \
  tests/test_ai_record.c \
  tests/test_fileop.c \
  tests/check-debug-command.sh \
  tests/check-debug-busy-keys.sh \
  tests/debug-busy-keys.allow \
  tests/test_debug_arguments.py \
  tests/test_debugger_busy_keys.py \
  tests/check-debug-place.sh \
  tests/debug-place.allow \
  tests/test_debugger_command_path.py \
  tests/debpath_place.c \
  tests/check-gdbmi-record.sh \
  tests/check-stack-rows.sh \
  tests/debug-command.allow \
  tests/check-chain-outcome.sh \
  tests/chain-outcome.allow \
  tests/check-session-end.sh \
  tests/session-end.allow \
  tests/check-esc-owner.sh \
  tests/check-program-end.sh \
  tests/check-egress-owner.sh \
  tests/check-sanitize-owner.sh \
  tests/esc-owner.allow \
  tests/check-waitline-owner.sh \
  tests/check-fd-reads.sh \
  tests/fd-reads.allow \
  tests/waitline-owner.allow \
  tests/check-program-row.sh \
  tests/program-row.allow \
  tests/program-row.backends \
  tests/test_progrow.c \
  tests/test_waitline.c \
  tests/test_pmsg.c \
  tests/check-path-buffers.sh \
  tests/path-buffers.allow \
  tests/check-help-buffers.sh \
  tests/help-buffers.allow \
  tests/check-fmt-writes.sh \
  tests/fmt-writes.allow \
  tests/check-number-fields.sh \
  tests/number-fields.allow \
  tests/test_number_parse.c \
  tests/test_number_fields.py \
  tests/check-selection-mode.sh \
  tests/check-list-entry.sh \
  tests/list-entry.allow \
  tests/test_listsel.c \
  tests/test_listorder.c \
  tests/test_file_manager_order.py \
  tests/test_winkind.c \
  tests/test_winkind_open.c \
  tests/test_winlife_poison.c \
  tests/test_window_life.py \
  tests/test_window_life_position.py \
  tests/test_beautify_golden.py \
  tests/test_work_beautify.py \
  tests/test_beautify_soft.py \
  tests/test_work_filemanager.py \
  tests/test_work_search.py \
  tests/test_work_look.py \
  tests/test_work_end.py \
  tests/test_work_open.py \
  tests/test_work_record.py \
  tests/test_work_replace.py \
  tests/test_work_save.py \
  tests/stub_write_window.c \
  tests/test_helpbuf.c \
  tests/test_fmt.c \
  tests/test_fit.c \
  tests/test_shown.c \
  tests/test_fieldview.c \
  tests/test_shown_bidi.py \
  tests/test_fit_oracle.py \
  tests/data/path-fit-cases.tsv \
  tests/data/bar-rows-wide.json \
  tests/test_fmt_sites.py \
  tests/test_ai_formatted_requests.py \
  tests/test_numtext.c \
  tests/test_rowfind_fold.c \
  tests/test_rowfind_dialect.c \
  tests/test_rowfind_fold_table.py \
  tools/gen-rowfind-fold.py \
  tests/test_compose_table.py \
  tools/gen-compose-table.py \
  tests/test_symbols.c \
  tests/check-symbols-languages.sh \
  tests/symbols \
  tests/test_syntax_colour_golden.py \
  tests/syntax_colour \
  tests/test_brkmatch.c \
  tests/test_errpat.c \
  tests/test_optval.c \
  tests/test_optline.c \
  tests/test_optline.py \
  tests/test_settings_rows_runner.py \
  tests/test_settings_save.py \
  tests/test_settings_long_values.py \
  tests/test_settings_files.py \
  tests/test_settings_project.py \
  tests/test_settings_folder.py \
  tests/run-settings-rows.sh \
  tests/shims/stop-write-1.c \
  tests/shims/stop-write-2.c \
  tests/shims/stop-write-3.c \
  tests/check-optline.sh \
  tests/optline-scan.awk \
  tests/test_option_codec.py \
  tests/x11/test_option_codec.py \
  tests/wayland/test_option_codec.py \
  tests/wayland/test_display_row.py \
  tests/x11/test_display_row.py \
  tests/x11/test_messages_click_time.py \
  tests/wayland/test_messages_click_time.py \
  tests/x11/test_sent_click_time.py \
  tests/test_child_fds.py \
  tests/x11/test_child_fds.py \
  tests/wayland/test_child_fds.py \
  tests/test_help_buffers.py \
  tests/x11/test_help_buffers.py \
  tests/wayland/test_help_buffers.py \
  tests/test_list_entry.py \
  tests/check-program-name.sh \
  tests/check-lsp-worksheet-close.sh \
  tests/check-tty-open.sh \
  tests/tty-open.allow \
  tests/check-wayland-frame.sh \
  tests/wayland-frame.allow \
  tests/check-wayland-keys.sh \
  tests/check-wayland-input-method.sh \
  tests/test_wlkeys.c \
  tests/test_wlim.c \
  tests/test_wlaxis.c \
  tests/test_chrome_hit.c \
  tests/check-test-seams.sh \
  tests/test_testseam.c \
  tests/test_test_seams.py \
  tests/test_test_crashes.py \
  tests/x11/test_test_seams.py \
  tests/test_refused_terminal.py \
  tests/test_mouse_buttons.py \
  tests/test_mouse_order.py \
  tests/test_paste_end_lost.py \
  tests/test_paste_limit_words.py \
  tests/test_paste_final_break.py \
  tests/test_term_key_reader.py \
  tests/wayland/test_test_seams.py \
  tests/test_key_burst.py \
  tests/x11/test_key_burst.py \
  tests/wayland/test_key_burst.py \
  tests/x11/test_key_stranded.py \
  tests/wayland/test_edit_model.py \
  tests/x11/test_edit_model.py \
  tests/wayland/test_key_queue.py \
  tests/check-x11-backbuf.sh \
  tests/check-x11-lost-owner.sh \
  tests/check-x11-resize-owner.sh \
  tests/check_x11_resize_owner.py \
  tests/check-walk-reads-no-key.sh \
  tests/check_walk_reads_no_key.py \
  tests/walk-reads-no-key.allow \
  tests/x11-lost-owner.allow \
  tests/test_xbackbuf.c \
  tests/test_xim.c \
  tests/check-x11-input-method.sh \
  tests/x11-queue-readers.txt \
  tests/x11/test_input_method.py \
  tests/x11/test_dead_keys.py \
  tests/x11/test_alt_side.py \
  tests/x11/test_modifier_under_box.py \
  tests/test_xcells.c \
  tests/test_hold.c \
  tests/test_grid.c \
  tests/check-grid-size.sh \
  tests/grid-size.allow \
  tests/test_utf8_cluster.c \
  tests/test_grid_cluster.c \
  tests/test_buffer_cols.c \
  tests/test_glyph_ink.c \
  tests/check-cluster.sh \
  tests/check-file-list-owner.sh \
  tests/cluster.allow \
  tests/test_grid_ncurses.py \
  tests/x11/test_grid.py \
  tests/x11-backbuf.allow \
  tests/build-config-row.sh \
  tests/test_wlframe.c \
  tests/test_wlsock.c \
  tests/wayland/test_socket_reader.py \
  tests/x11/test_socket_reader.py \
  tests/x11/test_small_grid_windows.py \
  tests/wayland/test_small_grid_windows.py \
  tests/test_small_screen_drag.py \
  tests/wayland/test_grid.py \
  tests/wayland/test_surface_bound.py \
  tests/wayland/test_question_own_key.py \
  tests/wayland/test_start_question_net.py \
  tests/wayland/test_display_lost.py \
  tests/x11/test_display_lost.py \
  tests/check-child-fds.sh \
  tests/child-fds.allow \
  tests/check-child-exec.sh \
  tests/check-unused-functions.sh \
  tests/child-exec-safe.allow \
  tests/child-led-safe.allow \
  tests/far-child-safe.allow \
  tests/gitlock-child-safe.allow \
  tests/walk-child-safe.allow \
  tests/check-child-wait.sh \
  tests/check-child-rest.sh \
  tests/check-sh-idiom.sh \
  tests/gnu-tool-options.table \
  tests/blank-c.awk \
  tests/blank-py.awk \
  tests/strip-cache.sh \
  tests/check-strip-cache.sh \
  tests/child-wait.allow \
  tests/program-name.allow \
  tests/check-box-layout.sh \
  tests/box-layout.allow \
  tests/check-keymap.sh \
  tests/check-keymap.allow \
  tests/check-key-space.sh \
  tests/check-row-keys.sh \
  tests/check_row_keys.py \
  tests/row-keys.allow \
  tests/check-term-key-reader.sh \
  tests/check-key-space.allow \
  tests/test_typed_text_is_text.py \
  tests/check-menus.sh \
  tests/check-menus.allow \
  tests/check-window-closed.sh \
  tests/window-closed.allow \
  tests/check-test-processes.sh \
  tests/check_test_processes.py \
  tests/test-processes.allow \
  tests/check-display-state.sh \
  tests/check_display_state.py \
  tests/display-state.allow \
  tests/display_state.py \
  tests/check-test-core-exits.sh \
  tests/check_test_core_exits.py \
  tests/test-core-exits.allow \
  tests/check-test-names.sh \
  tests/check_test_names.py \
  tests/check-test-threads.sh \
  tests/check_test_threads.py \
  tests/test-threads.allow \
  tests/check-test-real-tools.sh \
  tests/check_test_real_tools.py \
  tests/check-test-skips.sh \
  tests/check_test_skips.py \
  tests/test-skips.allow \
  tests/check-host-assumptions.sh \
  tests/check_host_assumptions.py \
  tests/host-assumptions.allow \
  tests/check-test-waits.sh \
  tests/check_test_waits.py \
  tests/check-test-tmp.sh \
  tests/check-sh-srcdir.sh \
  tests/check-c-test-tmp.sh \
  tests/check_test_tmp.py \
  tests/check-saved-text.sh \
  tests/check_saved_text.py \
  tests/check-comment-refs.sh \
  tests/check_comment_refs.py \
  tests/check-word-owner.sh \
  tests/word-owner.allow \
  tests/check-function-length.sh \
  tests/check_function_length.py \
  tests/function-length.allow \
  tests/check-ci-tools.sh \
  tests/check_ci_tools.py \
  tests/ci-tools.txt \
  tests/ci-install.sh \
  tests/ci-venv.sh \
  tests/ci-shard.sh \
  tests/ci-uncut-steps.txt \
  tests/stubs/no-grace/timeout \
  tests/inner_job_cut.py \
  tests/test_job_cut.py \
  tests/test_layer_shares.py \
  tests/harness/job_cut.py \
  tests/harness/evidence_overlay_depth.py \
  tests/harness/skew.py \
  tests/program_gate.py \
  tests/rows_part.py \
  tests/test-waits.allow \
  tests/one-shot-reads.allow \
  tests/row-skips.allow \
  tests/pane-reads.allow \
  tests/harness/suite_plan.py \
  tests/harness/macos-timings.json \
  tests/harness/suite-timings.json \
  tests/test-real-tools.allow \
  tests/engine_guard.py \
  tests/harness_tmp.py \
  tests/live_gate.py \
  tests/check_test_paths.py \
  tests/test-pane-needles.allow \
  tests/path-lengths-pyte.sh \
  tests/path-length-sentinels.txt \
  tests/test_menus.c \
  tests/test_commands.c \
  tests/test_key_codes_non_keys.py \
  tests/test_palette.py \
  tests/test_palette_symbols.py \
  tests/test_menu_golden.py \
  tests/test_menu_refusals.py \
  tests/test_menu_record.py \
  tests/menus \
  docs/chapters/menus-generated.texi \
  tests/check-keymap-docs.sh \
  tests/check-key-docs.sh \
  tests/check-language-docs.sh \
  tests/check_language_docs.py \
  tests/check-key-docs.allow \
  tests/test_keymap_docs.py \
  docs/chapters/keys-cua-1.6.txt \
  docs/chapters/keys-since-1.6.txt \
  docs/chapters/keys-borland-1.6.txt \
  docs/chapters/keys-modern-changes.texi \
  docs/chapters/keys-delivery.txt \
  tests/test_keys_session.py \
  tests/test_keys_delivery.py \
  tests/stubs/a68g/a68g \
  tests/stubs/stand_in_signals.py \
  tests/stubs/gdb \
  tests/stubs/gdb-long-record/gdb \
  tests/stubs/dlv-pause-runtime/dlv \
  tests/stubs/dap-late-launch/gdb \
  tests/stubs/gdb-dap-no-pause/gdb \
  tests/stubs/gdb-dap-no-program/gdb \
  tests/stubs/gdb-dap-pause-between-lines/gdb \
  tests/stubs/gdb-dap-pause-thread/gdb \
  tests/stubs/gdb-dap-silent/gdb \
  tests/stubs/gdb-no-library-symbols/gdb \
  tests/stubs/full-pipe/lldb-dap \
  tests/stubs/jdb/jdb \
  tests/stubs/legacy/legacy-debugger \
  tests/stubs/old-gdb/gdb \
  tests/stubs/pdb/python3 \
  tests/transcripts/gdb-where-library.txt \
  tests/transcripts/gdb-where.txt \
  tests/transcripts/gdb-watch-value.txt \
  tests/transcripts/gdb-watch-error.txt \
  tests/transcripts/pdb-stop.txt \
  tests/transcripts/pdb-watch-value.txt \
  tests/transcripts/pdb-watch-error.txt \
  tests/transcripts/jdb-stop.txt \
  tests/transcripts/jdb-watch-value.txt \
  tests/transcripts/jdb-watch-unknown.txt \
  tests/transcripts/jdb-interleave-8213954.txt \
  tests/transcripts/a68g-stop.txt \
  tests/transcripts/a68g-stop-wrapped.txt \
  tests/transcripts/a68g-watch-value.txt \
  tests/transcripts/a68g-watch-error.txt \
  tests/transcripts/legacy-stub-rows.txt \
  tests/transcripts/dbx-aix-session.txt \
  tests/transcripts/dbx-aix-redirect.txt \
  tests/transcripts/gdb-mi-break-error.txt \
  tests/transcripts/gdb-mi-break-insert.txt \
  tests/transcripts/gdb-mi-break-multiple.txt \
  tests/transcripts/gdb-mi-break-pending.txt \
  tests/transcripts/gdb-mi-exit.txt \
  tests/transcripts/gdb-mi-exit-octal.txt \
  tests/transcripts/gdb-mi-sigint.txt \
  tests/transcripts/gdb-mi-stack-eval.txt \
  tests/transcripts/gdb-mi-step-console.txt \
  tests/transcripts/gdb-mi-stop-breakpoint.txt \
  tests/test_checkheader.c \
  tests/test_fl_sel_len.c \
  tests/test_syntax_def.c \
  tests/test_synrow.c \
  tests/test_syntax_counts.c \
  tests/stub_synrow_parser.c \
  tests/test_clipboard.c \
  tests/test_lsp_doctor.c \
  tests/test_lsp_semantic.c \
  tests/test_lsp_truecolor.c \
  tests/test_dap.c \
  tests/test_dap_dlv.c \
  tests/test_dap_gdb.c \
  tests/test_dap_lldb.c \
  tests/test_utf8_border.py \
  tests/test_cluster_marks.py \
  tests/test_cluster_steps.py \
  tests/test_cluster_lsp.py \
  tests/test_cluster_places.py \
  tests/test_cluster_surfaces.py \
  tests/test_messages_cluster.py \
  tests/test_mouse_sgr_raw.py \
  tests/test_truecolor_console.py \
  tests/test_scrollbar.py \
  tests/test_search_over_a_wrap.py \
  tests/test_message_box_net.py \
  tests/test_question_own_key.py \
  tests/test_start_question.py \
  tests/test_start_question_boxes.py \
  tests/test_start_question_net.py \
  tests/test_start_question_words.py \
  tests/test_start_question_mends.py \
  tests/x11/test_start_question_mends.py \
  tests/wayland/test_start_question_mends.py \
  tests/test_start_question_low.py \
  tests/x11/test_start_question_low.py \
  tests/wayland/test_start_question_low.py \
  tests/test_list_window_small.py \
  tests/x11/test_list_window_small.py \
  tests/wayland/test_list_window_small.py \
  tests/test_file_manager_low.py \
  tests/x11/test_file_manager_low.py \
  tests/wayland/test_file_manager_low.py \
  tests/test_file_manager_one_list.py \
  tests/x11/test_file_manager_one_list.py \
  tests/wayland/test_file_manager_one_list.py \
tests/stubs/slowbuild/gcc \
  tests/test_commands_narrow_and_wide.py \
  tests/test_compile.py \
  tests/test_make_output.py \
  tests/hold_rows.py \
  tests/test_hold_drag_ends.py \
  tests/test_hold_end.py \
  tests/test_hold_end_key.py \
  tests/test_hold_callbacks.py \
  tests/test_hold_reentry.py \
  tests/test_hold_follow.py \
  tests/test_hold_geometry.py \
  tests/test_hold_thumb.py \
  tests/test_hold_menu_divider.py \
  tests/test_hold_menu_row.py \
  tests/test_hold_repeat.py \
  tests/test_build_cwd.py \
  tests/test_dialog_resize.py \
  tests/test_dialog_narrow.py \
  tests/test_dialog_ask_unseen.py \
  tests/test_dialog_prefix_key.py \
  tests/test_fm_options_kept.py \
  tests/test_esc_key.py \
  tests/test_fm_options_kept.py \
  tests/test_maxcol_paste.py \
  tests/test_mouse_tracking.py \
  tests/test_project_windows.py \
  tests/test_project_persist.py \
  tests/test_project_hold.py \
  tests/test_project_long_lines.py \
  tests/test_window_views.py \
  tests/test_window_title_cluster.py \
  tests/test_window_title_fit.py \
  tests/test_status_row_fit.py \
  tests/test_testdump.py \
  tests/test_window_menu.py \
  tests/test_block.py \
  tests/test_block_asan.py \
  tests/click_table.py \
  tests/test_click_popup.py \
  tests/test_click_table.py \
  tests/test_cursor_after_a_box.py \
  tests/test_click_shown.py \
  tests/test_click_typed_ahead.py \
  tests/test_clipboard_osc52.py \
  tests/test_clip_handover.py \
  tests/test_project_closed.py \
  tests/test_project_relative_name.py \
  tests/wpe_driver.py \
  tests/typed_keymap.py \
  tests/test_typed_keymap_check.py \
  tests/host_stub_perm.py \
  tests/host_tools.py \
  tests/deadfs.py \
  tests/procinfo.py \
  tests/test_keep.py \
  tests/keep_walk.py \
  tests/procinfo-record.sh \
  tests/test_procwitness.py \
  tests/build_config.py \
  tests/test_absent_binary.py \
  tests/test_config_aware_menu.py \
  tests/test_menu_edit.py \
  tests/test_menu_search.py \
  tests/test_menu_file.py \
  tests/test_menu_system.py \
  tests/test_menu_help.py \
  tests/test_menu_project.py \
  tests/test_menu_debug.py \
  tests/test_menu_status_bar.py \
  tests/test_popup_close_button.py \
  tests/test_scrollbar_glyphs.py \
  tests/test_keys_modified.py \
  tests/test_keymap_terminal.py \
  tests/test_private_modes.py \
  tests/test_joined_emoji.py \
  tests/test_terminal_focus.py \
  tests/test_terminal_owner.py \
  tests/test_wayland_keysym.py \
  tests/test_chrome_ascii.py \
  tests/test_algol68.py \
  tests/test_algol68_debug.py \
  tests/test_ga68.py \
  tests/test_ga68_debug.py \
  tests/test_go_dap.py \
  tests/test_messages_older_errors.py \
  tests/test_brk_closed_window.py \
  tests/test_break_places.py \
  tests/test_java_packages.py \
  tests/test_java_places.py \
  tests/test_pause_unanswered.py \
  tests/test_rust_dap.py \
  tests/test_lldb_exit_words.py \
  tests/test_scala_dap.py \
  tests/test_scala_pin_jdk.py \
  tests/test_dap_scala.c \
  tests/test_scala_lsp.py \
  tests/test_scala_lsp_complete.py \
  tests/test_scala_lsp_format.py \
  tests/test_scala_lsp_live.py \
  tests/test_scala_lsp_diag_marks.py \
  tests/test_scala_lsp_definition.py \
  tests/test_lsp_scala.c \
  tests/test_lsp_clangd.c \
  tests/test_clangd_lsp.py \
  tests/test_clangd_blanklines.py \
  tests/test_lsp_python.c \
  tests/test_pyte_colors.py \
  tests/test_python_lsp.py \
  tests/test_lsp_gopls.c \
  tests/test_gopls_lsp.py \
  tests/test_lsp_rust.c \
  tests/test_rust_lsp.py \
  tests/test_syntax_algol68.py \
  tests/test_syntax_data_comments.py \
  tests/test_syntax_row_owner.py \
  tests/x11/test_syntax_row_owner.py \
  tests/test_syntax_apostrophe.py \
  tests/x11/test_syntax_apostrophe.py \
  tests/x11/test_question_own_key.py \
  tests/x11/test_start_question_net.py \
  tests/test_syntax_directive.py \
  tests/x11/test_syntax_directive.py \
  tests/wayland/syntax_band.py \
  tests/wayland/test_syntax_apostrophe.py \
  tests/wayland/test_syntax_directive.py \
  tests/wayland/test_syntax_row_owner.py \
  tests/test_syntax_quotes.py \
  tests/test_debugger_watchdog.py \
  tests/test_macos_smoke.py \
  tests/wayland/close_proxy.py \
  tests/wayland/conftest.py \
  tests/wayland/test_menu_edit.py \
  tests/wayland/test_menu_by_mode.py \
  tests/wayland/test_popup_close_button.py \
  tests/wayland/test_clipboard.py \
  tests/wayland/test_clipboard_final_break.py \
  tests/wayland/test_clip_handover.py \
  tests/wayland/test_clipboard_slow_peer.py \
  tests/wayland/test_block_marking.py \
  tests/wayland/test_markers.py \
  tests/wayland/test_max_columns_cells.py \
  tests/wayland/test_menu_search.py \
  tests/wayland/test_menu_file.py \
  tests/wayland/test_menu_window.py \
  tests/wayland/test_menu_system.py \
  tests/wayland/test_menu_help.py \
  tests/wayland/test_keymap.py \
  tests/wayland/test_menu_nav.py \
  tests/wayland/test_menu_low_screen.py \
  tests/wayland/test_editor_options.py \
  tests/wayland/test_number_fields.py \
  tests/x11/conftest.py \
  tests/x11/matchbox-kbdconfig \
  tests/x11/test_editor_options.py \
  tests/x11/test_number_fields.py \
  tests/x11/test_block_marking.py \
  tests/x11/test_markers.py \
  tests/x11/test_max_columns_cells.py \
  tests/x11/incr_asker.py \
  tests/x11/incr_owner.py \
  tests/x11/incr_reader.py \
  tests/x11/request_watch.py \
  tests/x11/test_clipboard.py \
  tests/x11/test_crash_end.py \
  tests/x11/test_clipboard_final_break.py \
  tests/x11/test_clipboard_incr.py \
  tests/x11/test_clip_handover.py \
  tests/x11/test_clipboard_slow_owner.py \
  tests/x11/test_menu_edit.py \
  tests/x11/test_menu_by_mode.py \
  tests/x11/test_menu_search.py \
  tests/x11/test_menu_file.py \
  tests/x11/test_menu_system.py \
  tests/x11/test_menu_help.py \
  tests/x11/test_menu_window.py \
  tests/x11/test_menu_project.py \
  tests/x11/test_menu_run.py \
  tests/x11/test_keymap.py \
  tests/x11/test_alt_mask.py \
  tests/x11/test_menu_debug.py \
  tests/test_screen_owner.py \
  tests/x11/test_screen_owner.py \
  tests/wayland/test_screen_owner.py \
  tests/wayland/test_session_hooks_probe.py \
  tests/wayland/test_terminal_owner.py \
  tests/wayland/test_terminal_pane_marks.py \
  tests/x11/test_menu_status_bar.py \
  tests/x11/test_popup_close_button.py \
  tests/x11/test_terminal_owner.py \
  tests/x11/test_terminal_owner_session.py \
  tests/x11/test_terminal_pane_marks.py \
  tests/x11/test_user_screen.py \
  tests/x11/test_syntax_algol68.py \
  tests/inputs/README \
  tests/inputs/hello.c \
  tests/inputs/paint.c \
  tests/inputs/big.c \
  tests/inputs/two_errors.c \
  tests/inputs/hello.cpp \
  tests/inputs/hello.f90 \
  tests/inputs/hello.p \
  tests/inputs/hello.pl \
  tests/inputs/hello.py \
  tests/inputs/hello.cob \
  tests/inputs/hello.tex \
  tests/inputs/hello.a68 \
  tests/inputs/hello_ga68.a68 \
  tests/inputs/Hello.java \
  tests/edit_model/goldens \
  tests/eval/fixtures \
  tests/eval/mock \
  tests/conftest.py \
  tests/console/conftest.py \
  tests/console/test_console_tty_predicate.py \
  tests/console/vtprobe.c \
  tests/contain_probe.py \
  tests/contain_support.py \
  tests/deep_folder.py \
  tests/find_stand_in.py \
  tests/loopback_room.py \
  tests/dialog_place.py \
  tests/docs/picker-keyboard-investigation.md \
  tests/dot-names.allow \
  tests/own-doors.allow \
  tests/edit_model/blocks.py \
  tests/edit_model/lines.py \
  tests/edit_model/cdriver.py \
  tests/edit_model/covering.py \
  tests/edit_model/faultsweep.py \
  tests/edit_model/golden.py \
  tests/edit_model/gui_session.py \
  tests/edit_model/__init__.py \
  tests/edit_model/inventory.py \
  tests/edit_model/keymap.py \
  tests/edit_model/keytable.py \
  tests/edit_model/lockstep.py \
  tests/edit_model/model.py \
  tests/edit_model/option_row.py \
  tests/edit_model/option_rows.tsv \
  tests/edit_model/oracle.py \
  tests/edit_model/probe.py \
  tests/edit_model/render.py \
  tests/edit_model/rows.py \
  tests/edit_model/selfcheck.py \
  tests/edit_model/shrink.py \
  tests/edit_model/walk.py \
  tests/eval/lanes/external.py \
  tests/eval/lanes/__init__.py \
  tests/eval/lanes/xwpe_common.py \
  tests/eval/lanes/xwpe_mock.py \
  tests/eval/lanes/xwpe_ollama.py \
  tests/eval/lanes/xwpe_openai.py \
  tests/eval/README.md \
  tests/eval/baseline.py \
  tests/eval/fixture_proofs.py \
  tests/eval/relay.py \
  tests/eval/rescore.py \
  tests/eval/run.py \
  tests/eval/score.py \
  tests/eval/selfcheck.py \
  tests/git_standin.py \
  tests/gui_owner.py \
  tests/harness/ai-agent-tools-and-policy/manifest.json \
  tests/harness/ai-capture-wait/manifest.json \
  tests/harness/ai-chat-pane/manifest.json \
  tests/harness/ai-contain/manifest.json \
  tests/harness/ai-edit-and-patch/manifest.json \
  tests/harness/ai-edit-journeys/manifest.json \
  tests/harness/ai-menu-and-popups/manifest.json \
  tests/harness/ai-options-dialog/manifest.json \
  tests/harness/ai-reply-end/manifest.json \
  tests/harness/ai-tool-line-shown/manifest.json \
  tests/harness/ai-record-forged/manifest.json \
  tests/harness/ai-foreign-rows/manifest.json \
  tests/harness/ai-web-url-long/manifest.json \
  tests/harness/ai-runtime/manifest.json \
  tests/harness/bottom-bar/manifest.json \
  tests/harness/box-layout/manifest.json \
  tests/harness/buffer-owner/manifest.json \
  tests/harness/checkpoint-record/manifest.json \
  tests/harness/child-exec-safe/manifest.json \
  tests/harness/child-fds/manifest.json \
  tests/harness/process-identity/manifest.json \
  tests/harness/child-tty/manifest.json \
  tests/harness/child-wait/manifest.json \
  tests/harness/chosen-names/manifest.json \
  tests/harness/compile-and-messages/manifest.json \
  tests/harness/config-aware-tests/manifest.json \
  tests/harness/debugger-integration/manifest.json \
  tests/harness/dialog-engine/manifest.json \
  tests/harness/display-owner/manifest.json \
  tests/harness/edit-model/manifest.json \
  tests/harness/empty-list-entry/manifest.json \
  tests/harness/error-patterns/manifest.json \
  tests/harness/file-manager-typeahead/manifest.json \
  tests/harness/harness.py \
  tests/harness/held-button/manifest.json \
  tests/harness/help-buffers/manifest.json \
  tests/harness/install-script/manifest.json \
  tests/harness/key-work/manifest.json \
  tests/harness/line-endings/manifest.json \
  tests/harness/list-entry/manifest.json \
  tests/harness/macos-platform/manifest.json \
  tests/harness/macos_junit.py \
  tests/harness/modern-keymap/manifest.json \
  tests/harness/number-fields/manifest.json \
  tests/harness/option-codec/manifest.json \
  tests/harness/option-line/manifest.json \
  tests/harness/path-buffers/manifest.json \
  tests/harness/platform/manifest.json \
  tests/harness/program-name/manifest.json \
  tests/harness/read-owner/manifest.json \
  tests/harness/run-folder/manifest.json \
  tests/harness/run.sh \
  tests/harness/screen-owner/manifest.json \
  tests/harness/selection-mode/manifest.json \
  tests/harness/session-end/manifest.json \
  tests/harness/editor-end/manifest.json \
  tests/harness/field-resize/manifest.json \
  tests/harness/term-key-reader/manifest.json \
  tests/harness/terminal-owner/manifest.json \
  tests/harness/SPLIT-TEXTS.txt \
  tests/harness/UNCLAIMED.txt \
  tests/harness/UNMAPPED.txt \
  tests/harness/unsaved-text/manifest.json \
  tests/harness/window-closed/manifest.json \
  tests/harness/xwperc-sections/manifest.json \
  tests/host_git.py \
  tests/premise.py \
  tests/inner_console_layer.py \
  tests/inner_row_clock.py \
  tests/live_ai.py \
  tests/one_row_basetemp.py \
  tests/one_row_incoherent.py \
  tests/terminfo.py \
  tests/test_ai_advanced_dialog.py \
  tests/test_ai_advanced_limit.py \
  tests/test_ai_agent_answer.py \
  tests/test_ai_agent_budget.py \
  tests/test_ai_agent_dial_contracts.py \
  tests/test_ai_agent_engine_contracts.py \
  tests/test_ai_agent_gaps.py \
  tests/test_ai_agent_local_cut.py \
  tests/test_ai_agent_loop.py \
  tests/test_ai_run_loop.py \
  tests/test_ai_loop_honest.py \
  tests/test_ai_pane_row_edges.py \
  tests/test_ai_agent_local_options.py \
  tests/test_ai_agent_local_think.py \
  tests/test_ai_agent_preview.py \
  tests/test_ai_agent_project_instructions.py \
  tests/test_ai_agent.py \
  tests/test_ai_agent_reply_modal.py \
  tests/test_ai_agent_run_contracts.py \
  tests/test_ai_agent_run_visibility.py \
  tests/test_ai_agent_screen_oracle.py \
  tests/test_ai_agent_tool_contracts.py \
  tests/test_ai_agent_tool_safety.py \
  tests/test_ai_agent_write.py \
  tests/test_ai_apply_patch.py \
  tests/test_ai_approval_in_view.py \
  tests/test_ai_approval_whole.py \
  tests/test_ai_async_live.py \
  tests/test_ai_async.py \
  tests/test_ai_attention.py \
  tests/test_ai_bottombar_click.py \
  tests/test_ai_cancel.py \
  tests/test_ai_capabilities_prompt.py \
  tests/test_ai_asked_not_judging.py \
  tests/test_ai_capture_keys.py \
  tests/test_ai_commit_family_esc.py \
  tests/test_ai_chat_opens_first.py \
  tests/test_ai_typed_through.py \
  tests/test_ai_unsaved_window.py \
  tests/test_run_end_keyboard.py \
  tests/x11/test_ai_run_end_keyboard.py \
  tests/wayland/test_ai_run_end_keyboard.py \
  tests/test_ai_capture_wait.py \
  tests/test_ai_changeset_bounds.py \
  tests/test_ai_changeset_own_places.py \
  tests/test_ai_checkpoint_folders.py \
  tests/test_ai_changeset_gitfacts.py \
  tests/test_ai_changeset_long_workspace.py \
  tests/test_ai_changeset_overlay_page.py \
  tests/test_ai_changeset_marks.py \
  tests/test_ai_changeset.py \
  tests/test_ai_changeset_scope.py \
  tests/test_ai_chat_ctrl_ae.py \
  tests/test_ai_chat_error.py \
  tests/test_ai_chat_history_window.py \
  tests/test_ai_chat_input_contracts.py \
  tests/test_ai_chat_input_paste_limit.py \
  tests/test_ai_chat_investigate_live.py \
  tests/test_ai_chat_pane_contracts.py \
  tests/test_ai_chat.py \
  tests/test_ai_chat_short_reply.py \
  tests/test_ai_chat_tool_preamble.py \
  tests/test_ai_chat_turn_contracts.py \
  tests/test_ai_chat_web.py \
  tests/test_ai_chosen_names.py \
  tests/test_ai_claudecli_live.py \
  tests/test_ai_claudecli_init_gate.py \
  tests/test_ai_claudecli_stale_model.py \
  tests/test_ai_claudecli_web.py \
  tests/test_ai_claude_workspace_header.py \
  tests/test_ai_complete_preview.py \
  tests/test_ai_complete.py \
  tests/test_ai_compose.py \
  tests/test_ai_compose_paste.py \
  tests/test_ai_consent_contracts.py \
  tests/test_ai_consent.py \
  tests/test_ai_contain_abstract_sockets.py \
  tests/test_ai_commit_dies.py \
  tests/test_ai_contain_credentials.py \
  tests/test_ai_contain_path_spelling.py \
  tests/test_ai_contain_d185_apply_fixes.py \
  tests/test_ai_contain_d185_box_fixes.py \
  tests/test_ai_contain_d185_commit_fixes.py \
  tests/test_ai_contain_d185_commit_reads.py \
  tests/test_ai_contain_d185_hooks_more.py \
  tests/test_ai_wait_leave.py \
  tests/test_ai_contain_d185_hooks.py \
  tests/test_ai_contain_d185_hooks_trust2.py \
  tests/test_ai_contain_d185_hooks_trust3.py \
  tests/test_ai_contain_d185_hooks_trust.py \
  tests/test_ai_contain_d186_refused.py \
  tests/test_ai_contain_desktop.py \
  tests/test_ai_contain_egress.py \
  tests/test_ai_contain_egress_hosts.py \
  tests/test_ai_contain_end_all.py \
  tests/test_ai_contain_end_ladder.py \
  tests/test_ai_contain_lease_wait.py \
  tests/test_ai_contain_lease_wait_chat.py \
  tests/test_ai_contain_ollama_filter.py \
  tests/test_ai_contain_git_escapes.py \
  tests/test_ai_contain_git.py \
  tests/test_ai_contain_home.py \
  tests/test_ai_contain_ways_out.py \
  tests/ways_out_probe.py \
  tests/test_ai_home_workspace.py \
  tests/test_ai_home_engine.py \
  tests/test_ai_contain_host_services.py \
  tests/test_ai_contain_marks.py \
  tests/test_ai_contain_controls.py \
  tests/test_ai_contain_path_links.py \
  tests/test_ai_contain_path_sockets.py \
  tests/test_ai_contain_process.py \
  tests/test_ai_contain_report.py \
  tests/test_ai_contain_round10.py \
  tests/test_ai_contain_round11.py \
  tests/test_ai_contain_round12.py \
  tests/test_ai_contain_round13.py \
  tests/test_ai_contain_round5.py \
  tests/test_ai_contain_round8.py \
  tests/test_ai_contain_round9.py \
  tests/test_ai_contain_second_mount.py \
  tests/test_ai_contain_swap.py \
  tests/test_ai_contain_host_check.py \
  tests/test_ai_contain_host_swap.py \
  tests/test_ai_contain_overlay_hold.py \
  tests/test_ai_contain_overlay_hold_async.py \
  tests/test_ai_contain_hold_helper.py \
  tests/test_ai_contain_taint.py \
  tests/test_ai_contain_taint_engine.py \
  tests/test_ai_contain_taint_net.py \
  tests/test_ai_contain_watch.py \
  tests/test_ai_contain_wide_root.py \
  tests/test_ai_contain_writes.py \
  tests/test_ai_context.py \
  tests/test_ai_diagnostics.py \
  tests/test_ai_diff_overlay.py \
  tests/test_ai_edit_block_blanks.py \
  tests/test_ai_edit_blocked_contracts.py \
  tests/test_ai_edit_fence_marks.py \
  tests/test_ai_edit_indent.py \
  tests/test_box_reflow_queued_keys.py \
  tests/test_message_box_reflow.py \
  tests/test_start_box_reflow_text.py \
  tests/test_message_box_reflow_net.py \
  tests/test_startcmd_reflow.py \
  tests/test_startcmd_reflow_pages.py \
  tests/test_startcmd_reflow_keys.py \
  tests/test_ai_edit_context_window.py \
  tests/test_ai_edit_contracts.py \
  tests/test_ai_edit_entry_contracts.py \
  tests/test_ai_edit_error_guard.py \
  tests/test_ai_edit_hook_contracts.py \
  tests/test_ai_edit_hook_loop.py \
  tests/test_ai_edit_hook.py \
  tests/test_ai_edit_hunks.py \
  tests/test_ai_edit_longline.py \
  tests/test_ai_edit_ollama_stream_end.py \
  tests/test_ai_edit_pending_window.py \
  tests/test_ai_edit_polish.py \
  tests/test_ai_edit.py \
  tests/test_ai_edit_reply_cleaning.py \
  tests/test_ai_edit_reply_guard.py \
  tests/test_ai_edit_reply_modal.py \
  tests/test_ai_edit_request_body.py \
  tests/test_ai_edit_selection.py \
  tests/test_ai_edit_waiting_line.py \
  tests/test_ai_edit_wrapped_lines.py \
  tests/test_ai_endpoint_down.py \
  tests/test_ai_endpoint_path.py \
  tests/test_ai_find_servers.py \
  tests/test_ai_fix_build.py \
  tests/test_ai_fix_build_quoting.py \
  tests/test_ai_glob.py \
  tests/test_ai_host_ask_box.py \
  tests/test_ai_host_taken_up.py \
  tests/test_ai_host_talk.py \
  tests/test_ai_record_editors.py \
  tests/test_ai_clear_read_still.py \
  tests/test_ai_host_ask_next.py \
  tests/test_ai_host_ask_p4.py \
  tests/test_ai_host_ask_write.py \
  tests/test_ai_host_dial_and_interrupt.py \
  tests/test_ai_host_dies_with_editor.py \
  tests/test_ai_host_farewell.py \
  tests/test_ai_held_from_before.py \
  tests/test_ai_host_nudge.py \
  tests/test_ai_host_review_turn.py \
  tests/test_ai_host.py \
  tests/test_ai_host_text.py \
  tests/test_ai_host_write_names.py \
  tests/test_ai_identity.py \
  tests/test_ai_inputbar.py \
  tests/test_ai_input_utf8.py \
  tests/test_ai_input_wrap.py \
  tests/test_ai_journeys.py \
  tests/test_ai_key_clear_text.py \
  tests/test_ai_leaks.py \
  tests/test_ai_picker_fit.py \
  tests/test_ai_pane.py \
  tests/test_ai_line_endings.py \
  tests/test_ai_live.py \
  tests/test_ai_llamacpp.py \
  tests/test_ai_lsp_bar.py \
  tests/test_ai_menu_door_contracts.py \
  tests/test_ai_menu_dropdown_contracts.py \
  tests/test_ai_menu_engine_contracts.py \
  tests/test_ai_menu_plain_editor.py \
  tests/test_ai_menu.py \
  tests/test_ai_menu_quick_rows.py \
  tests/test_ai_menu_repaint.py \
  tests/test_ai_model_autopick.py \
  tests/test_ai_model_fallback.py \
  tests/test_ai_model_reason_cells.py \
  tests/test_ai_ollama_down.py \
  tests/test_ai_ollama_live.py \
  tests/test_ai_ollama_thinking.py \
  tests/test_ai_options_contracts.py \
  tests/test_ai_options_persist.py \
  tests/test_ai_options.py \
  tests/test_ai_options_cancel.py \
  tests/test_ai_options_key_server.py \
  tests/test_ai_options_render.py \
  tests/test_options_probe.py \
  tests/test_ai_options_web.py \
  tests/test_ai_overlay_repaint.py \
  tests/test_ai_pane_copy.py \
  tests/test_ai_pane_dock.py \
  tests/test_ai_pane_pair_paint.py \
  tests/test_ai_pane_first_row.py \
  tests/test_ai_pane_placement.py \
  tests/test_ai_pane_quit.py \
  tests/test_ai_pane_reflow.py \
  tests/test_ai_pane_roles.py \
  tests/test_ai_pane_save_and_limit.py \
  tests/test_ai_pane_scroll_lock.py \
  tests/test_ai_pane_wrap_agent.py \
  tests/test_ai_pane_wrap.py \
  tests/test_ai_pane_wrap_refusal.py \
  tests/test_ai_net_events.py \
  tests/test_ai_pending_lock.py \
  tests/test_ai_question_net.py \
  tests/test_ai_net_rows.py \
  tests/test_ai_question_two_keys.py \
  tests/test_ai_review_typed.py \
  tests/test_ai_second_kinds.py \
  tests/test_ai_box_clicks.py \
  tests/test_ai_box_clicks_aim.py \
  tests/test_ai_pane_clicks.py \
  tests/test_ai_pane_clicks_aim.py \
  tests/test_ai_pane_clicks_held.py \
  tests/test_ai_question_in_view.py \
  tests/test_ai_question_line_back.py \
  tests/test_ai_question_mouse.py \
  tests/test_ai_question_typed_text.py \
  tests/test_ai_persist.py \
  tests/test_ai_plan_approval.py \
  tests/test_ai_plan_checklist.py \
  tests/test_ai_plan_live.py \
  tests/test_ai_plan_multiline.py \
  tests/test_ai_plan.py \
  tests/test_ai_policy.py \
  tests/test_ai_prefix_key.py \
  tests/test_ai_project_memory.py \
  tests/test_ai_prompt_accelerators.py \
  tests/test_ai_prompt_popup_contracts.py \
  tests/test_ai_prompt.py \
  tests/test_ai_provider_key.py \
  tests/test_ai_queue.py \
  tests/test_ai_question_row.py \
  tests/test_ai_read_scope.py \
  tests/test_ai_read_windows.py \
  tests/test_ai_reload_identity.py \
  tests/test_ai_review_box_contracts.py \
  tests/test_ai_runtime.py \
  tests/connect_late_shim.c \
  tests/test_ai_scroll.py \
  tests/test_ai_session.py \
  tests/test_ai_session_per_folder.py \
  tests/test_ai_slash.py \
  tests/test_ai_snapshot_scope.py \
  tests/test_ai_status.py \
  tests/test_ai_tls.py \
  tests/test_ai_toggle.py \
  tests/test_ai_tool_children.py \
  tests/test_ai_tool_feedback.py \
  tests/test_ai_tool_forms.py \
  tests/test_ai_body_text.py \
  tests/test_ai_native_tools.py \
  tests/test_ai_write_box_title.py \
  tests/test_ai_notice_before_running.py \
  tests/test_ai_tool_line_asked.py \
  tests/test_ai_tool_tty.py \
  tests/test_ai_transcript_save.py \
  tests/test_ai_web_fetch.py \
  tests/test_ai_web_url_long.py \
  tests/test_ai_web_search.py \
  tests/test_ai_workspace_links.py \
  tests/test_ai_workspace_protected.py \
  tests/test_autosave_copy.py \
  tests/test_backend_forced.py \
  tests/test_backspace.py \
  tests/test_basetemp_parent.py \
  tests/test_bottom_bar_after_dialog.py \
  tests/test_bounded_end.py \
  tests/test_bottom_bar_fit.py \
  tests/test_bar_fit_narrow.py \
  tests/test_bar_run_input.py \
  tests/test_bar_more_windows.py \
  tests/test_bar_debug_windows.py \
  tests/x11/test_bar_click_quit.py \
  tests/wayland/test_bar_click_quit.py \
  tests/x11/test_bar_fit_narrow.py \
  tests/wayland/test_bar_fit_narrow.py \
  tests/test_box_layout_loops.py \
  tests/test_box_layout.py \
  tests/test_brkmatch_bounds.py \
  tests/test_bsp_start.py \
  tests/test_lsp_bar_name.py \
  tests/test_lsp_missing_line.py \
  tests/test_buffer_owner.py \
  tests/test_build_long_path.py \
  tests/test_build_own_rows.py \
  tests/test_child_end_letgo.py \
  tests/test_child_ends.py \
  tests/test_child_exec.py \
  tests/test_child_signals.py \
  tests/test_child_writes.py \
  tests/test_chosen_config_names.py \
  tests/test_ci_shard.py \
  tests/test_clipboard_longline.py \
  tests/test_close_buffer_keys.py \
  tests/test_close_save_fails.py \
  tests/test_compile_and_messages.py \
  tests/test_console_layer.py \
  tests/crash_rows.py \
  tests/test_crash_file.py \
  tests/test_crash_handler.py \
  tests/test_cursor_keys_over_a_wrap.py \
  tests/test_dead_mount.py \
  tests/test_dead_mount_work.py \
  tests/test_mounted_folder.py \
  tests/test_ai_big_project.py \
  tests/test_far_walks.py \
  tests/test_quick_open_limits.py \
  tests/test_slow_folder_end.py \
  tests/test_slow_folder_files.py \
  tests/test_delete_word_over_a_wrap.py \
  tests/test_rows_filled.py \
  tests/test_debugged_output_whole.py \
  tests/test_debugged_program_terminal.py \
  tests/test_gdb_holds_the_end.py \
  tests/test_terminal_outlives.py \
  tests/test_debugger_chain_outcome.py \
  tests/test_debugger_command_length.py \
  tests/test_default_compiler.py \
  tests/test_ai_host_init.py \
  tests/test_ai_host_web_switch.py \
  tests/test_ai_provenance.py \
  tests/test_markers_undo.py \
  tests/tool_result.py \
  tests/test_debugger_dies_with_editor.py \
  tests/test_debugger_ends.py \
  tests/test_built_lines.py \
  tests/test_built_lines_rewritten.py \
  tests/test_response_files.py \
  tests/test_debugger_integration.py \
  tests/test_debug_prefix_after_end.py \
  tests/test_debug_switch_owner.py \
  tests/test_debug_terminal_name.py \
  tests/test_deep_folder.py \
  tests/test_describe_children.py \
  tests/test_procinfo_descendants.py \
  tests/test_dialog_field_paste.py \
  tests/test_dialog_field_utf8.py \
  tests/test_dialog_field_long_text.py \
  tests/test_dialog_leaks.py \
  tests/test_dialog_text_utf8.py \
  tests/test_dump_key_count.py \
  tests/test_editing_commands.py \
  tests/test_edit_model_blocks.py \
  tests/test_edit_model_cdriver.py \
  tests/test_edit_model_channel.py \
  tests/test_edit_model_covering.py \
  tests/test_edit_model_golden.py \
  tests/test_edit_model_keytable.py \
  tests/test_edit_model_lines.py \
  tests/test_edit_model_wrap_keys.py \
  tests/test_wrap_row_start.py \
  tests/test_edit_model_gui_keys.py \
  tests/test_edit_model_lockstep.py \
  tests/test_edit_model_machine.py \
  tests/test_edit_model_rows.py \
  tests/test_edit_model_rules.py \
  tests/test_edit_model_shrink.py \
  tests/test_edit_model_faults.py \
  tests/test_edit_model_move_bytes.py \
  tests/test_edit_model_vai.py \
  tests/test_edit_model_beautify_record.py \
  tests/test_edit_model_undo_places.py \
  tests/test_edit_model_followups.py \
  tests/test_edit_model_fault_prefix.py \
  tests/test_edit_model_whole_rows.py \
  tests/test_edit_model_line_places.py \
  tests/test_edit_model_letters_kept.py \
  tests/test_edit_model_paste.py \
  tests/test_edit_model_tab_indent.py \
  tests/test_edit_model_tab_width.py \
  tests/test_edit_model_terminfo.py \
  tests/test_edit_model_text_places.py \
  tests/test_edit_model_undo_cursor.py \
  tests/test_edit_model_utf8_positions.py \
  tests/desk_work_rig.py \
  tests/test_callback_says.py \
  tests/x11/test_callback_says.py \
  tests/wayland/test_callback_says.py \
  tests/test_desk_work.py \
  tests/test_flash_owner.py \
  tests/x11/test_desk_work.py \
  tests/wayland/test_desk_work.py \
  tests/test_empty_desktop.py \
  tests/test_empty_list_enter.py \
  tests/test_engine_guard.py \
  tests/test_error_patterns.py \
  tests/test_esc_owner.py \
  tests/test_file_drag_wide.py \
  tests/test_file_manager_close.py \
  tests/test_file_manager_copy.py \
  tests/test_file_manager_questions.py \
  tests/test_fm_save_as_ways_out.py \
  tests/test_file_manager_folder.py \
  tests/test_file_manager_layout.py \
  tests/test_file_manager_key_row.py \
  tests/x11/test_file_manager_key_row.py \
  tests/wayland/test_file_manager_key_row.py \
  tests/test_list_no_name.py \
  tests/test_file_manager_names.py \
  tests/test_file_manager_rows.py \
  tests/test_file_manager_typeahead.py \
  tests/test_file_shell.py \
  tests/test_finish_out_of_a_library.py \
  tests/test_find_regex_hit.py \
  tests/test_find_regex_owner.py \
  tests/test_body_shown_form.py \
  tests/test_find_stray_bytes.py \
  tests/test_first_run.py \
  tests/test_gdbmi_probe.py \
  tests/test_git_standin.py \
  tests/test_gui_owner_log.py \
  tests/test_sanitizer_report.py \
  tests/test_display_state.py \
  tests/test_gui_owner.py \
  tests/test_harness_tmp.py \
  tests/test_harness_verdicts.py \
  tests/test_help_info.py \
  tests/test_his_pace.py \
  tests/test_host_git.py \
  tests/test_host_tools.py \
  tests/test_rows_part.py \
  tests/test_input_eof.py \
  tests/test_keymap_measured.py \
  tests/test_legacy_debuggers.py \
  tests/test_indent_keeps_the_cursor.py \
  tests/test_last_line_as_a_block.py \
  tests/test_line_commands.py \
  tests/test_line_commands_undo_places.py \
  tests/test_line_endings.py \
  tests/test_line_is_one_line.py \
  tests/test_project_gone.py \
  tests/test_lsp_doctor_icons.py \
  tests/test_lsp_doctor_paint.py \
  tests/test_lsp_file_lines.py \
  tests/test_lsp_reopened.py \
  tests/test_lsp_late_answer.py \
  tests/test_lsp_menu.py \
  tests/test_lsp_on_the_loop.py \
  tests/test_lsp_pick_fit.py \
  tests/test_system_info_fit.py \
  tests/test_lsp_positions.py \
  tests/test_lsp_turn_gap.py \
  tests/test_lsp_server_end.py \
  tests/test_dap_adapter_end.py \
  tests/test_macos_platform.py \
  tests/test_messages_wrap.py \
  tests/test_menu_console_mouse.py \
  tests/test_menu_nav.py \
  tests/test_menu_low_screen.py \
  tests/test_menu_run.py \
  tests/test_modern_keys.py \
  tests/test_opt_dialog_buttons.py \
  tests/test_opt_dialog_click.py \
  tests/test_opt_dialog_drag.py \
  tests/test_opt_dialog_engine.py \
  tests/test_opt_dialog_keeppos.py \
  tests/test_opt_dialog_move.py \
  tests/test_opt_dialog_paste.py \
  tests/test_opt_dialog_place.py \
  tests/test_option_file_sections.py \
  tests/test_option_reader.py \
  tests/test_option_save.py \
  tests/test_opt_label_click.py \
  tests/test_other_child_signals.py \
  tests/test_overwrite_question.py \
  tests/test_paste_crlf.py \
  tests/test_paste_memory.py \
  tests/test_paste_read.py \
  tests/test_path_cuts.py \
  tests/test_path_debugger.py \
  tests/test_pause_in_a_wait.py \
  tests/test_pause_at_a_held_stop.py \
  tests/test_pause_adapter_rests.py \
  tests/test_gdb_step_recursion.py \
  tests/test_path_length.py \
  tests/test_pipe_window.py \
  tests/test_position_writers.py \
  tests/test_procinfo.py \
  tests/test_header_loop.py \
  tests/test_program_name.py \
  tests/test_progrow_run.py \
  tests/test_project_compile.py \
  tests/test_project_empty_compiler.py \
  tests/test_project_objects.py \
  tests/test_project_names.py \
  tests/test_project_save_ahead.py \
  tests/x11/test_project_save_ahead.py \
  tests/wayland/test_project_save_ahead.py \
  tests/test_question_not_asked.py \
  tests/test_error_jump_folder.py \
  tests/test_question_not_drawn.py \
  tests/test_dialog_not_drawn.py \
  tests/test_question_typeahead.py \
  tests/test_readonly_marker.py \
  tests/test_read_refused.py \
  tests/test_read_waits_load.py \
  tests/test_resize_ncurses.py \
  tests/test_resize_last_cell.py \
  tests/test_key_codes_narrow.py \
  tests/test_walk_no_memory_ncurses.py \
  tests/test_row_clock.py \
  tests/test_row_budget_mark.py \
  tests/test_run_ends.py \
  tests/test_run_folder.py \
  tests/test_run_kind.py \
  tests/test_save_as_copy.py \
  tests/test_save_identity.py \
  tests/test_screen_owner_boxes.py \
  tests/test_screen_owner_callbacks.py \
  tests/test_screen_owner_modal.py \
  tests/test_screen_owner_refused.py \
  tests/test_selection_mode.py \
  tests/test_short_commands.py \
  tests/test_show_definition.py \
  tests/test_signal_save.py \
  tests/test_startcmd.py \
  tests/test_start_whole.py \
  tests/test_startplan_debug.py \
  tests/test_startplan_gdb_apart.py \
  tests/test_startplan_gdb_dap.py \
  tests/test_startplan_gdb_trust.py \
  tests/test_stop_without_source.py \
  tests/test_typed_before_the_program.py \
  tests/test_startplan_pdb_jdb_apart.py \
  tests/test_startplan.py \
  tests/test_startplan_run.py \
  tests/test_suite_plan.py \
  tests/test_syntax_def_token.py \
  tests/test_syntax_home.py \
  tests/test_terminal_modes.py \
  tests/test_terminfo.py \
  tests/test_trace_size_limit.py \
  tests/test_undo_layout.py \
  tests/test_undo_mark_ends.py \
  tests/test_undo_of_a_replaced_selection.py \
  tests/test_change_all_long_line.py \
  tests/test_words_in_any_script.py \
  tests/test_user_screen.py \
  tests/test_utf8_truncated_lead.py \
  tests/test_utf8_typing.py \
  tests/test_waitline_owner.py \
  tests/test_wait_owner.py \
  tests/test_premise.py \
  tests/test_wait_scale.py \
  tests/test_window_close_button.py \
  tests/test_window_closed.py \
  tests/test_window_kind.py \
  tests/test_window_no_file.py \
  tests/test_wpe_driver_env.py \
  tests/test_wpe_driver_readers.py \
  tests/test_pane_view_line.py \
  tests/test_undo_marks_over_wraps.py \
  tests/test_redo_of_an_overwrite.py \
  tests/test_replace_selected_text.py \
  tests/test_replace_long_line.py \
  tests/test_replace_one_by_one.py \
  tests/test_replace_groups.py \
  tests/test_search_backward_same_hits.py \
  tests/test_replace_back_from_cursor.py \
  tests/test_change_all_table.py \
  tests/test_control_letters_keep_the_column.py \
  tests/test_indent_of_a_wrapped_line.py \
  tests/test_wrapped_letters_keep_breakpoints.py \
  tests/test_write_owner.py \
  tests/test_xdg.py \
  tests/wayland/test_ai_agent_write.py \
  tests/wayland/test_ai_tool_line_shown.py \
  tests/wayland/test_ai_record_forged.py \
  tests/wayland/test_editor_end.py \
  tests/wayland/test_dialog_moved_restores.py \
  tests/wayland/test_dialog_move_one_flush.py \
  tests/wayland/test_dialog_drag_one_flush.py \
  tests/wayland/test_dialog_prefix_overwrite.py \
  tests/wayland/test_field_resize.py \
  tests/wayland/test_ai_host_ask_write.py \
  tests/wayland/test_ai_host_talk.py \
  tests/wayland/test_ai_approval_in_view.py \
  tests/wayland/test_ai_capture_keys.py \
  tests/wayland/test_ai_wait_esc_at_once.py \
  tests/wayland/test_ai_capture_wait.py \
  tests/wayland/test_ai_compose_paste.py \
  tests/wayland/test_ai_stall_keys.py \
  tests/wayland/test_ai_contain_apply_unsaved.py \
  tests/wayland/test_ai_contain_box_view.py \
  tests/wayland/test_ai_contain_d185_commit_fixes.py \
  tests/wayland/test_ai_contain_d185_hooks.py \
  tests/wayland/test_ai_contain_display.py \
  tests/wayland/test_ai_contain_lease_wait.py \
  tests/wayland/test_ai_contain_report.py \
  tests/wayland/test_ai_diff.py \
  tests/wayland/test_ai_git_question.py \
  tests/wayland/test_ai_git_settings_box.py \
  tests/wayland/test_ai_menu.py \
  tests/wayland/test_ai_contain_lookups.py \
  tests/wayland/test_ai_contain_engine_keys.py \
  tests/wayland/test_ai_contain_taint.py \
  tests/wayland/test_ai_find_servers.py \
  tests/wayland/test_ai_options.py \
  tests/wayland/test_ai_options_cancel.py \
  tests/wayland/test_options_probe.py \
  tests/wayland/test_ai_pane.py \
  tests/wayland/test_ai_pane_pair_paint.py \
  tests/wayland/test_ai_model_list_fit.py \
  tests/wayland/test_ai_picker.py \
  tests/wayland/test_ai_picker_mouse.py \
  tests/wayland/test_ai_question_row.py \
  tests/wayland/test_click_popup_gui.py \
  tests/wayland/test_click_table_gui.py \
  tests/wayland/test_drag_notes_once.py \
  tests/wayland/test_cursor_block_left.py \
  tests/wayland/test_double_click_word.py \
  tests/wayland/test_ai_prefix_key.py \
  tests/wayland/test_ai_resize.py \
  tests/wayland/test_ai_question_net.py \
  tests/wayland/test_ai_net_rows.py \
  tests/wayland/test_ai_question_two_keys.py \
  tests/wayland/test_ai_question_focus.py \
  tests/wayland/test_ai_second_kinds.py \
  tests/wayland/test_ai_box_clicks.py \
  tests/wayland/test_ai_pane_clicks.py \
  tests/wayland/test_ai_tool_line_asked.py \
  tests/wayland/test_bounded_end.py \
  tests/wayland/test_box_reflow_queued_keys.py \
  tests/wayland/test_box_layout_gaps.py \
  tests/wayland/test_box_layout_loops.py \
  tests/wayland/test_box_layout.py \
  tests/wayland/test_breakpoint_hollow.py \
  tests/wayland/test_child_end_letgo_display.py \
  tests/wayland/test_child_end_letgo.py \
  tests/wayland/test_child_exec.py \
  tests/wayland/test_close_save_fails.py \
  tests/wayland/test_dap_answer_wait.py \
  tests/wayland/test_debug_answer_wait.py \
  tests/wayland/test_debug_focus_trace.py \
  tests/wayland/test_debugger_chain_outcome.py \
  tests/wayland/test_debugger_command_length.py \
  tests/wayland/test_debugger_ends.py \
  tests/wayland/test_debug_no_ctty.py \
  tests/wayland/test_dialog_field_utf8.py \
  tests/wayland/test_replace_back_from_cursor.py \
  tests/wayland/test_search_backward_same_hits.py \
  tests/wayland/test_drag_keys.py \
  tests/wayland/test_empty_list_enter.py \
  tests/wayland/test_ai_input_wrap.py \
  tests/wayland/test_file_manager_folder.py \
  tests/wayland/test_file_manager_names.py \
  tests/wayland/test_gdb_long_record.py \
  tests/wayland/test_finish_outermost.py \
  tests/wayland/test_debug_first_stop.py \
  tests/wayland/test_debugged_output_whole.py \
  tests/wayland/test_debugged_program_terminal.py \
  tests/wayland/test_signal_box_row.py \
  tests/wayland/test_bsp_launch.py \
  tests/wayland/test_legacy_debuggers.py \
  tests/wayland/test_hold_end.py \
  tests/wayland/test_hold_end_key.py \
  tests/wayland/test_hold_reentry.py \
  tests/wayland/test_hold_follow.py \
  tests/wayland/test_hold_geometry.py \
  tests/wayland/test_hold_thumb.py \
  tests/wayland/test_hold_menu_divider.py \
  tests/wayland/test_hold_menu_row.py \
  tests/wayland/test_press_fact.py \
  tests/wayland/test_title_close.py \
  tests/wayland/test_hold_repeat.py \
  tests/wayland/test_key_repeat.py \
  tests/wayland/test_crash_end.py \
  tests/wayland/test_dead_keys.py \
  tests/wayland/test_modifier_under_box.py \
  tests/wayland/test_input_method.py \
  tests/wayland/test_line_commands.py \
  tests/wayland/test_line_endings.py \
  tests/wayland/test_list_entry.py \
  tests/wayland/test_lsp_positions.py \
  tests/wayland/test_lsp_turn_gap.py \
  tests/wayland/test_lsp_server_end.py \
  tests/wayland/test_lsp_start_box_letters.py \
  tests/wayland/test_menu_debug.py \
  tests/wayland/test_modern_keys.py \
  tests/wayland/test_palette.py \
  tests/wayland/test_palette_symbols.py \
  tests/wayland/test_mouse_buttons.py \
  tests/wayland/test_mouse_scroll.py \
  tests/wayland/test_option_reader.py \
  tests/wayland/test_path_cuts.py \
  tests/wayland/test_settings_long_values.py \
  tests/wayland/test_path_length.py \
  tests/wayland/test_pointer_queue.py \
  tests/wayland/test_position_mouse.py \
  tests/wayland/test_program_name.py \
  tests/wayland/test_question_typeahead.py \
  tests/wayland/test_work_look.py \
  tests/wayland/test_work_search.py \
  tests/wayland/test_readonly_padlock.py \
  tests/wayland/test_walk_no_memory_wayland.py \
  tests/wayland/test_resize_mouse.py \
  tests/wayland/test_resize.py \
  tests/wayland/test_run_folder.py \
  tests/wayland/test_run_typing.py \
  tests/wayland/test_screen_owner_boxes.py \
  tests/wayland/test_screen_owner_callbacks.py \
  tests/wayland/test_seed_text.py \
  tests/wayland/test_selection_keys.py \
  tests/wayland/test_selection_mode.py \
  tests/wayland/test_short_command_cancel.py \
  tests/wayland/test_show_definition.py \
  tests/wayland/test_signal_save.py \
  tests/wayland/test_signal_threads.py \
  tests/wayland/test_stack_bottom_row.py \
  tests/wayland/test_startcmd.py \
  tests/wayland/test_startcmd_floor.py \
  tests/wayland/test_startcmd_floor_start.py \
  tests/wayland/test_start_whole.py \
  tests/wayland/test_startplan_boxes.py \
  tests/wayland/test_startplan_debug.py \
  tests/wayland/test_startplan.py \
  tests/wayland/test_startplan_run.py \
  tests/wayland/test_typed_keymap.py \
  tests/wayland/test_typed_text_is_text.py \
  tests/wayland/test_ui_trace.py \
  tests/wayland/test_user_screen.py \
  tests/wayland/test_utf8_border_cells.py \
  tests/wayland/test_cluster_marks.py \
  tests/wayland/test_cluster_pixels.py \
  tests/wayland/test_cluster_steps.py \
  tests/wayland/test_body_shown_form.py \
  tests/wayland/test_shown_bidi.py \
  tests/wayland/test_utf8_typing.py \
  tests/wayland/test_waitline_both.py \
  tests/wayland/test_scrollbar_pixels.py \
  tests/wayland/test_scrollbar_under_box.py \
  tests/wayland/test_window_zoom_redraw.py \
  tests/wayland/test_window_title_cluster.py \
  tests/wayland/test_window_title_fit.py \
  tests/wayland/test_status_row_fit.py \
  tests/wayland/test_window_kind.py \
  tests/wayland/test_window_life_composer.py \
  tests/wayland/test_window_life_position.py \
  tests/wayland/test_window_life.py \
  tests/wayland/test_window_no_file.py \
  tests/wayland/test_write_owner.py \
  tests/x11/colormap_filler.py \
  tests/x11/fake_shim.c \
  tests/x11/fontconfig-empty.conf \
  tests/x11/test_ai_agent_write.py \
  tests/x11/test_ai_tool_line_shown.py \
  tests/x11/test_ai_record_forged.py \
  tests/x11/test_ai_host_ask_write.py \
  tests/x11/test_ai_host_talk.py \
  tests/x11/host_talk_bin/claude \
  tests/x11/test_ai_approval_in_view.py \
  tests/x11/test_ai_capture_keys.py \
  tests/x11/test_ai_wait_esc_at_once.py \
  tests/x11/test_ai_capture_wait.py \
  tests/x11/test_ai_compose_paste.py \
  tests/x11/test_ai_stall_keys.py \
  tests/x11/test_ai_contain_apply_unsaved.py \
  tests/x11/test_ai_contain_box_view.py \
  tests/x11/test_ai_contain_engine_keys.py \
  tests/x11/test_ai_contain_d185_commit_fixes.py \
  tests/x11/test_ai_contain_d185_hooks.py \
  tests/x11/test_ai_contain_display.py \
  tests/x11/test_ai_contain_lease_wait.py \
  tests/x11/test_ai_contain_report.py \
  tests/x11/test_ai_diff.py \
  tests/x11/test_ai_git_question.py \
  tests/x11/test_ai_git_settings_box.py \
  tests/x11/test_ai_menu.py \
  tests/x11/test_ai_contain_lookups.py \
  tests/x11/test_ai_contain_taint.py \
  tests/x11/test_ai_find_servers.py \
  tests/x11/test_ai_options.py \
  tests/x11/test_ai_options_cancel.py \
  tests/x11/test_options_probe.py \
  tests/x11/test_ai_pane.py \
  tests/x11/test_ai_pane_pair_paint.py \
  tests/x11/test_ai_model_list_fit.py \
  tests/x11/test_ai_picker.py \
  tests/x11/test_ai_picker_mouse.py \
  tests/x11/test_ai_question_row.py \
  tests/x11/test_click_popup_gui.py \
  tests/x11/test_click_table_gui.py \
  tests/x11/test_drag_notes_once.py \
  tests/x11/test_core_font.py \
  tests/x11/test_cursor_block_left.py \
  tests/x11/test_press_beside.py \
  tests/x11/test_double_click_word.py \
  tests/x11/test_ai_prefix_key.py \
  tests/x11/test_ai_resize.py \
  tests/x11/test_ai_question_net.py \
  tests/x11/test_ai_net_rows.py \
  tests/x11/test_ai_question_two_keys.py \
  tests/x11/test_ai_question_focus.py \
  tests/x11/test_ai_second_kinds.py \
  tests/x11/test_ai_box_clicks.py \
  tests/x11/test_ai_pane_clicks.py \
  tests/x11/test_ai_tool_line_asked.py \
  tests/x11/test_bounded_end.py \
  tests/x11/test_box_reflow_queued_keys.py \
  tests/x11/test_box_layout_gaps.py \
  tests/x11/test_box_layout_loops.py \
  tests/x11/test_box_layout.py \
  tests/x11/test_breakpoint_hollow.py \
  tests/x11/test_child_end_letgo_display.py \
  tests/x11/test_child_end_letgo.py \
  tests/x11/test_child_exec.py \
  tests/x11/test_close_save_fails.py \
  tests/x11/test_dap_answer_wait.py \
  tests/x11/test_debug_answer_wait.py \
  tests/x11/test_debug_focus.py \
  tests/x11/test_debugger_chain_outcome.py \
  tests/x11/test_debugger_command_length.py \
  tests/x11/test_debugger_ends.py \
  tests/x11/test_debug_no_ctty.py \
  tests/x11/test_debug_pause_key.py \
  tests/x11/test_debug_running_cursor.py \
  tests/x11/test_debug_prefix_after_end.py \
  tests/x11/test_dialog_field_paste.py \
  tests/x11/test_dialog_field_utf8.py \
  tests/x11/test_replace_back_from_cursor.py \
  tests/x11/test_search_backward_same_hits.py \
  tests/x11/test_drag_keys.py \
  tests/x11/test_empty_list_enter.py \
  tests/x11/test_expose.py \
  tests/x11/test_file_manager_close.py \
  tests/x11/test_ai_input_wrap.py \
  tests/x11/test_file_manager_folder.py \
  tests/x11/test_file_manager_names.py \
  tests/x11/test_font_query.py \
  tests/x11/test_gdb_long_record.py \
  tests/x11/test_finish_outermost.py \
  tests/x11/test_debug_first_stop.py \
  tests/x11/test_debugged_output_whole.py \
  tests/x11/test_debugged_program_terminal.py \
  tests/x11/test_signal_box_row.py \
  tests/x11/test_hold_end.py \
  tests/x11/test_hold_end_display.py \
  tests/x11/test_hold_end_key.py \
  tests/x11/test_hold_reentry.py \
  tests/x11/test_hold_follow.py \
  tests/x11/test_hold_geometry.py \
  tests/x11/test_hold_thumb.py \
  tests/x11/test_hold_menu_divider.py \
  tests/x11/test_hold_menu_row.py \
  tests/x11/test_press_fact.py \
  tests/x11/test_title_close.py \
  tests/x11/test_hold_repeat.py \
  tests/x11/test_click_modifiers.py \
  tests/x11/test_bsp_launch.py \
  tests/x11/test_legacy_debuggers.py \
  tests/x11/test_line_commands.py \
  tests/x11/test_line_endings.py \
  tests/x11/test_list_entry.py \
  tests/x11/test_lsp_positions.py \
  tests/x11/test_lsp_turn_gap.py \
  tests/x11/test_lsp_server_end.py \
  tests/x11/test_lsp_start_box_letters.py \
  tests/x11/test_macos_resize.py \
  tests/x11/test_menu_nav.py \
  tests/x11/test_menu_low_screen.py \
  tests/x11/test_modern_keys.py \
  tests/x11/test_palette.py \
  tests/x11/test_palette_symbols.py \
  tests/x11/test_mouse_buttons.py \
  tests/x11/test_mouse_menu.py \
  tests/x11/test_mouse_scroll.py \
  tests/x11/test_option_reader.py \
  tests/x11/test_palette_display.py \
  tests/x11/test_path_cuts.py \
  tests/x11/test_settings_long_values.py \
  tests/x11/test_path_length.py \
  tests/x11/test_pcmap.py \
  tests/x11/test_pointer_queue.py \
  tests/x11/test_position_mouse.py \
  tests/x11/test_program_name.py \
  tests/x11/test_question_typeahead.py \
  tests/x11/test_work_build.py \
  tests/wayland/test_work_build.py \
  tests/x11/test_work_displays.py \
  tests/wayland/test_work_displays.py \
  tests/x11/test_work_look.py \
  tests/x11/test_work_search.py \
  tests/x11/test_work_look_expose.py \
  tests/test_work.c \
  tests/x11/test_resize.py \
  tests/x11/test_run_folder.py \
  tests/x11/test_run_in_xterm.py \
  tests/x11/test_no_terminal.py \
  tests/wayland/test_no_terminal.py \
  tests/x11/test_run_typing.py \
  tests/x11/test_screen_owner_boxes.py \
  tests/x11/test_screen_owner_callbacks.py \
  tests/x11/test_seed_text.py \
  tests/x11/test_selection_keys.py \
  tests/x11/test_selection_mode.py \
  tests/x11/test_session_hooks_probe.py \
  tests/x11/test_session_owner.py \
  tests/x11/test_shim_hooks_inert.py \
  tests/x11/test_short_command_cancel.py \
  tests/x11/test_show_definition.py \
  tests/x11/test_short_command_repaint.py \
  tests/x11/test_signal_save.py \
  tests/x11/test_signal_threads.py \
  tests/x11/test_stack_bottom_row.py \
  tests/x11/test_startcmd.py \
  tests/x11/test_start_whole.py \
  tests/x11/resize_owner.py \
  tests/x11/test_start_box_reflow_text.py \
  tests/x11/test_startcmd_reflow.py \
  tests/x11/test_startplan_boxes.py \
  tests/x11/test_startplan_short.py \
  tests/x11/test_startplan_debug.py \
  tests/x11/test_startplan.py \
  tests/x11/test_startplan_run.py \
  tests/x11/test_typed_keymap.py \
  tests/x11/test_typed_text_is_text.py \
  tests/x11/test_utf8_border_cells.py \
  tests/x11/test_cluster_marks.py \
  tests/x11/test_cluster_pixels.py \
  tests/x11/test_cluster_steps.py \
  tests/x11/test_body_shown_form.py \
  tests/x11/test_shown_bidi.py \
  tests/x11/test_utf8_typing.py \
  tests/x11/test_waitline_both.py \
  tests/x11/test_window_kind.py \
  tests/x11/test_window_life_composer.py \
  tests/x11/test_window_life_position.py \
  tests/x11/test_window_life.py \
  tests/x11/test_window_no_file.py \
  tests/x11/test_scrollbar_pixels.py \
  tests/x11/test_scrollbar_under_box.py \
  tests/x11/test_window_zoom_redraw.py \
  tests/x11/test_window_title_cluster.py \
  tests/x11/test_window_title_fit.py \
  tests/x11/test_status_row_fit.py \
  tests/x11/test_write_owner.py \
  tests/check-dist-files.sh \
  tests/check-install-script.sh \
  tests/check-install-pages.sh \
  tests/check-asan-copy.sh \
  tests/check-run-tests-python.sh \
  tests/dist-files.allow \
  BUILDING.md \
  HACKING.md \
  HACKING-DAP.md \
  HACKING-LSP.md \
  ROADMAP.md \
  WAYLAND-TESTING.txt \
  xwpe.de.1 \
  icons/xwpe.desktop \
  docs/AI.md \
  docs/LSP.md \
  docs/ide-setup.md \
  docs/terminals.md \
  docs/install \
  docs/sources/identicalsoftware-maillist.md \
  docs/examples/scala-lsp/actions.scala \
  docs/chapters/czech-review-1998.texi \
  docs/chapters/lug-s-debugger-de.texi \
  contrib/bsd-test/run_tests.sh \
  contrib/bsd-test/xvfb_smoke.sh \
  tools/compiletest.c
