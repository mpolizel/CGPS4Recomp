"""The game's language (cgps4.ini language, a UE4 culture code; the launcher's Language setting).

Concrete Genie takes its text and voices from the console's language, but only among the languages
of its region (the game's param.sfo USER_DEFINED_PARAM_1; the program holds one list per region).
Every copy ships the files of all of them, so a language of another region also changes the region
the game is told, and only then: the copy's own files are not touched."""

# UE4 culture: SCE_SYSTEM_PARAM_LANG code
CODES = {
    'ja': 0, 'en-US': 1, 'fr': 2, 'es': 3, 'de': 4, 'it': 5, 'nl': 6, 'pt': 7, 'ru': 8, 'ko': 9,
    'zh-Hant': 10, 'zh-Hans': 11, 'fi': 12, 'sv': 13, 'da': 14, 'no': 15, 'pl': 16, 'pt-BR': 17,
    'en-GB': 18, 'tr': 19, 'es-419': 20, 'ar': 21, 'cs': 23, 'hu': 24, 'el': 25, 'ro': 26, 'th': 27,
}
# The lists in the program (01.07: 0x59086f0, five pointers), by USER_DEFINED_PARAM_1.
REGIONS = (
    ('en-US', 'es-419', 'fr', 'pt-BR'),                                             # America
    ('en-GB', 'ar', 'cs', 'da', 'nl', 'fi', 'fr', 'de', 'el', 'hu', 'it', 'no',     # Europe
     'pl', 'pt', 'ro', 'ru', 'es', 'sv', 'tr'),
    ('ja', 'en-US'),                                                                # Japan
    ('en-US', 'zh-Hant', 'ko', 'th'),                                               # Asia
    ('zh-Hans',),                                                                   # China
)


def region(language, own):
    """The region to tell the game: its own when that one has the language."""
    if language not in CODES or (0 <= own < len(REGIONS) and language in REGIONS[own]):
        return own
    return next(i for i, languages in enumerate(REGIONS) if language in languages)
