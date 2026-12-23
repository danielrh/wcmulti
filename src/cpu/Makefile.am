SUBDIRS = core_full core_normal core_dyn_x86 core_dynrec
AM_CPPFLAGS = -I$(top_builddir)/include -I$(top_srcdir)/include -I$(top_builddir)/src -I$(top_srcdir)/wclobby/include

noinst_LIBRARIES = libcpu.a
libcpu_a_SOURCES = callback.cpp cpu.cpp flags.cpp modrm.cpp modrm.h core_full.cpp instructions.h	\
		   paging.cpp lazyflags.h core_normal.cpp core_simple.cpp core_prefetch.cpp \
		   core_dyn_x86.cpp core_dynrec.cpp \
		   wc_net.h net_config.h wcnet_memory.h wcnet_memory.cpp wcnet_code.h wcnet_log.h wcnet_log.cpp \
		   wcnet_game.h wcnet_game.cpp wcnet_ds.def wcnet_ports.h wcnet_rv.h wcnet_retrovega.h wcnet_retrovega.cpp wcnet_academy.h wcnet_academy.cpp \
		   wcnet_perf.h wcnet_perf.cpp \
		   wcnet_vm.h wcnet_vm.cpp wcnet_transport.h wcnet_transport.cpp wcnet_entities.h wcnet_entities.cpp \
		   wcnet_events.h wcnet_events.cpp wcnet_session.h wcnet_session.cpp wcnet_hooks.cpp \
		   wcnet_lobby.h wcnet_lobby.cpp wcnet_lab.h wcnet_lab.cpp wcnet_tie.h wcnet_tie.cpp wcnet_tie_session.h wcnet_tie_session.cpp wcnet_tie_controls.cpp wcnet_tie_cockpit.cpp wcnet_tie_pa.cpp wcnet_tie_pa.h wcnet_tie_voice.cpp wcnet_priv.h wcnet_priv.cpp wcnet_priv_controls.cpp wcnet_priv_hires.h wcnet_priv_hires.cpp wcnet_wch.h wcnet_wch.cpp wcnet_wch_font.h wcnet_wire.h wcnet_wire.cpp wcnet_priv_native.h wcnet_priv_native.cpp wcnet_priv_session.cpp wcnet_priv_crew.cpp wcnet_priv_ships.h wcnet_priv_ships.cpp wcnet_priv_cockpit.cpp wcnet_priv_convs.cpp wcnet_priv_convs.inc wcnet_priv_stiletto.h wcnet_priv_demon.h wcnet_tv.h wcnet_tv.cpp wcnet_tv_sig.h wcnet_tv_session.cpp wcnet_tv_pilot.cpp wcnet_tv_span.cpp wcnet_tv_split.cpp wcnet_rap.h wcnet_rap.cpp wcnet_p2.h wcnet_p2.cpp wcnet_p2_session.cpp wcnet_p2_ships.cpp wcnet_p2_cockpit.cpp wcnet_p2_cockpits.h wcnet_wc3.h wcnet_wc3.cpp wcnet_wc3_session.cpp wcnet_rap_session.cpp wcnet_rap_sig.h wcnet_tiedemo.h wcnet_tiedemo.cpp wcnet_tiedemo_session.cpp wcnet_tiedemo_campaign.cpp wcnet_tiedemo_controls.cpp wcnet_tiedemo_missions.h wcnet_xw.h wcnet_xw.cpp wcnet_xw_session.cpp wcnet_xw_controls.cpp wcnet_xw640.h wcnet_xw640.cpp wcnet_xw640_onepass.cpp wcnet_xw640_trace.cpp wcnet_xw640_native.cpp wcnet_xw640_stars.cpp wcnet_xw640_fast.cpp wcnet_t640_game.h wcnet_xw640_names.h wcnet_tdm_game.h wcnet_xw_tdm_names.h wcnet_ipx.h wcnet_ipx.cpp wcnet_armada.h wcnet_armada.cpp wcnet_armada_hires.h wcnet_armada_hires.cpp wcnet_armada_art.h wcnet_armada_art.cpp wcnet_tie640.h wcnet_tie640.cpp wcnet_tie640_fast.cpp wcnet_tie640_stars.cpp wcnet_tie640_native.cpp wcnet_tie640_trace.cpp wcnet_tie640_onepass.cpp \
		   wcnet_doom.h wcnet_doom.cpp wcnet_doom_session.cpp wcnet_doomnet.h \
		   wcnet_wolf.h wcnet_wolf.cpp wcnet_wolf_session.cpp wcnet_wolf_sig.h

if FUNARRAY_CORE
PREPROCESSED_FILES = core_simple_fun.ii core_normal_fun.ii core_prefetch_fun.ii
FUN_INCLUDES = core_simple_fun.h core_normal_fun.h core_prefetch_fun.h

# This is a dummy library to get Automake to generate dependencies
noinst_LIBRARIES += libextfun.a
libextfun_a_SOURCES = core_normal.cpp core_simple.cpp core_prefetch.cpp
libextfun_a_CPPFLAGS = $(AM_CPPFLAGS) -DGET_X86_FUNCTIONS

# This actually generates preprocessed files,
# only using the library for dependencies.
# Emscripten -s options in CXXFLAGS cause problems and must be excluded.
CXXPP = $(CXX) $(DEFS) $(DEFAULT_INCLUDES) $(INCLUDES) \
        $(AM_CPPFLAGS) $(CPPFLAGS)
core_simple_fun.ii: libextfun.a
	$(CXXPP) -DGET_X86_FUNCTIONS -E core_simple.cpp > $@
core_normal_fun.ii: libextfun.a
	$(CXXPP) -DGET_X86_FUNCTIONS -E core_normal.cpp > $@
core_prefetch_fun.ii: libextfun.a
	$(CXXPP) -DGET_X86_FUNCTIONS -E core_prefetch.cpp > $@

# Convert preprocessed code to files that can be included to
# build actual CPU core
BUILT_SOURCES = $(FUN_INCLUDES)
CLEANFILES = $(PREPROCESSED_FILES) $(FUN_INCLUDES)
$(FUN_INCLUDES): extractfun.py $(PREPROCESSED_FILES)
	python extractfun.py || rm -f $(FUN_INCLUDES)
endif
