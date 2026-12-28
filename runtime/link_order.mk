# Link order for the save states (runtime/src/state.c): everything a state copies sits
# between rt_snap_begin.o and rt_snap_end.o; the parts a state must not touch (the
# window and menu, settings, the harness link, the worker threads, file caches) come
# after. Needs GOBJS and ROBJS.
# A state is also good for a later build as long as everything up to and including state.c is unchanged (the game's
# code, the runtime's core, the copied memory's layout): the threads' stacks hold return addresses into that code
# only. So state.c comes right after the copied part, then the rest, and last the button layer (assist.c,
# assist_st.c), which changes in most builds: its memory isn't in a state (state.c calls assist_state_loaded() after
# a load), and its code only moves code after it. arena.c (the threads' stacks) sits with state.c, before the movable part. ui_begin.c / ui_end.c mark where the movable code and memory are
# (a state whose stacks point into it is good for its own build only). Text keeps this order only without GCC's
# hot / cold function sections: build.sh / build_win.sh compile the runtime with -fno-reorder-functions
# -fno-reorder-blocks-and-partition.
STATE_OUT := state arena ui_begin update selftest interp3d texfilter texfilter_hd itemicons menuart textfont texfilter_hq2 texfilter_hq3 texfilter_hq4 control font gl3d gl3d_fx gl3d_show interp9 keybind padbind frontend_headless frontend_sdl hostmic launcher mapobj pool prof romfs settings single single_draw single_boards single_hud clips texpack ui2d bg2d tr assist assist_st assist_st_ui assist_st_rail ph_orig_stubs_late ui_end
STATE_OUTOBJS := $(addprefix rt_,$(addsuffix .o,$(STATE_OUT)))
# A Windows wildcard may put hle_debug before hle9. The total snapshot size
# stays the same, but g_cpu9 moves into another field of a saved state.
# Use the original bytewise order for the core regardless of the host locale.
LINKOBJS := rt_snap_begin.o $(GOBJS) $(sort $(filter-out $(STATE_OUTOBJS) rt_snap_begin.o rt_snap_end.o,$(ROBJS))) rt_snap_end.o $(STATE_OUTOBJS)
# The movable part's constants must not land among the core's either (2026-12-16, PH 0.9.8: a state from the build
# before crashed on load in the ARM7's core: a call through its bus table, k_bus7, which had moved). On Linux, GCC puts
# string literals and float constants in mergeable sections (.rodata.str*, .rodata.cst*) that the linker joins into
# one block at the first object having them (early in the core), so the button layer's new literals moved the core's
# constants after them; and tables of pointers (const char *names[]) go in .data.rel.ro after the core's tables, which
# the pins (tools/pin_layout.py) hold at their end, so growing them moved the core's tables down. So the movable part
# is compiled without mergeable constants and as position-dependent code (its tables then go in its own .rodata,
# after the core's). Windows (PE) has neither kind of section: no change there.
$(filter-out rt_state.o rt_arena.o,$(STATE_OUTOBJS)): RFLAGS += -fno-merge-constants -fno-pie
HOT_OUTOBJS := rt_armcore.o rt_arm7.o rt_mem9.o rt_hle9.o rt_spu.o rt_sched.o rt_dmatimer.o rt_io9.o rt_dispatch.o rt_gpu2d.o rt_gpu3d.o rt_gl3d.o rt_gl3d_fx.o rt_gl3d_show.o rt_interp3d.o rt_texfilter.o rt_texfilter_hd.o rt_ui2d.o rt_bg2d.o rt_textfont.o rt_single.o rt_single_draw.o rt_single_hud.o rt_single_boards.o rt_pool.o
$(HOT_OUTOBJS): RFLAGS += -O3
