"""Per-game settings for the games this port runs (by title id in sce_sys/param.sfo).

modules: bundled sce_module PRX files linked into the image (link_modules.py), in order.
env:     run.py defaults for that game (the user's own environment still wins).
"""
from pathlib import Path

# MediEvil (2019, Unreal Engine 4). NpToolkit2 is the game's own PSN toolkit; the runtime
# answers its system calls as an offline console. GoW3's temporal upscaler hooks and image
# readback mode do not fit this renderer: off and linear (otherwise surfaces turn black).
MEDIEVIL = {
    'name': 'MediEvil',
    'modules': ('libc.prx', 'libSceFios2.prx', 'libSceNpToolkit2.prx'),
    'env': {'GOW3_UPSCALER': 'none', 'GOW3_READBACK_LINEAR': '1', 'GOW3_VBLANK_HZ': '60'},
    # Render resolution through a UE4 config override pak (ue4_override.py), up to 4K.
    'ue4_render_scale': True,
}
# Title IDs of MediEvil releases: America, Europe (also the Digital Deluxe Edition).
MEDIEVIL_IDS = ('CUSA11227', 'CUSA12982')

# Concrete Genie (2019, Unreal Engine 4, PSVR extras). Same engine family as MediEvil; the UE4
# render-scale override pak stays off until its console variables are checked on this game.
CONCRETE_GENIE = {
    'name': 'Concrete Genie',
    # The Bink plugin and codec the game loads itself (sceKernelLoadStartModule + sceKernelDlsym):
    # linked up front, found again by file name (runtime_extra.c).
    'modules': ('libc.prx', 'libSceFios2.prx', 'libSceNpToolkit2.prx',
                'prx/bink2ps4.prx', 'prx/binkpluginps4.prx'),
    'env': {'GOW3_UPSCALER': 'none', 'GOW3_READBACK_LINEAR': '1', 'GOW3_VBLANK_HZ': '60',
            # Hint-less mappings start above the game's fixed reservations (0x1000000000,
            # 0x2000000000, 0x3000000000): runtime_memory.c search_base().
            'GOW3_VA_SEARCH_BASE': '0x8000000000',
            # UE 4.17's View buffer layout and passes for the UE4 hooks (vk_ue4_view.h).
            'GOW3_UE4_ENGINE': '4.17',
            # Painting aims with the pad's motion sensor: the right stick stands in for it
            # (runtime_pad.c) on pads without one.
            'GOW3_PAD_STICK_GYRO': '1'},
    # DLSS upscaling (run.py): the 3D scene renders at the render scale and DLSS rebuilds the
    # output size at the game's own upscale. The PlayStation VR plugin sets r.ScreenPercentage by
    # code, so the runtime sets it as from the console (GOW3_UE4_FORCE_CVARS) through its
    # IConsoleVariable*, which its registration stores at an image offset of each eboot build.
    # One entry per analysed build: 01.00 (the base game) and 01.07 (its update).
    'ue4_late_dlss': (
        {'eboot_sha256': '2bbe1400a9bcde30712079700453b70ff3bc902aca629e382499eb9098c40e79',
         # r.ScreenPercentage: registered at 0xc2373c.
         'screen_percentage_slot': 0x5cd2b68,
         # t.MaxFPS (30 in DefaultGame.ini): registered at 0x2f8f60e, run.py cg_fps.
         'max_fps_slot': 0x611d070,
         # r.SetRes (a string cvar, default 1280x720): registered at 0x2f8f3bb, cg_output.
         'setres_slot': 0x611ce08},
        {'eboot_sha256': '06f143de47f23a3ba0506e642148e2a553465bcf1e604d986ba246e5fb133e51',
         # The same registrations at 0xc4ee6c, 0x2fba7de and 0x2fba58b.
         'screen_percentage_slot': 0x5d0b6c8,
         'max_fps_slot': 0x6155c00,
         'setres_slot': 0x6155998},
    ),
}
CONCRETE_GENIE_IDS = ('CUSA11834',)

PROFILES = {
    **{title: MEDIEVIL for title in MEDIEVIL_IDS},
    **{title: CONCRETE_GENIE for title in CONCRETE_GENIE_IDS},
    'CUSA01623': {
        'name': 'God of War III',
        'modules': ('libc.prx', 'libSceFios2.prx'),
        'env': {},
    },
}
DEFAULT = {'name': None, 'modules': ('libc.prx', 'libSceFios2.prx'), 'env': {}}


def title_id(game):
    """TITLE_ID of a game folder, or None."""
    try:
        from prepare import sfo
        return sfo((Path(game) / 'sce_sys' / 'param.sfo').read_bytes()).get('TITLE_ID')
    except (OSError, ValueError, ImportError):
        return None


def profile(game):
    """The profile of a game folder (DEFAULT for unknown games)."""
    found = PROFILES.get(title_id(game) or '')
    if not found:
        return DEFAULT
    # Only modules the dump actually ships are linked.
    modules = tuple(m for m in found['modules']
                    if (Path(game) / (m if '/' in m else f'sce_module/{m}')).is_file())
    return {**found, 'modules': modules}
