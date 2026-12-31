from paths import ROOT
import hashlib
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

from patches import (compile_patches, external_patches, external_selection, compile_external,
                     game_profile, selected_patches, patch_requirements)

GENIE = ROOT / 'patches/ConcreteGenie.xml'
GENIE_IDS = {'CUSA11834', 'CUSA11875'}
VERSIONS = ('01.00', '01.07')
SEGMENTS = [(0, 0x6000000)]


EXTERNAL = """<?xml version="1.0"?>
<Patch>
  <TitleID><ID>CUSA11834</ID></TitleID>
  <Metadata Title="Concrete Genie" Name="On" Author="x" PatchVer="1.0" AppVer="01.07" AppElf="eboot.bin" isEnabled="true">
    <PatchList><Line Type="bytes" Address="0x00401000" Value="9090"/></PatchList>
  </Metadata>
  <Metadata Title="Concrete Genie" Name="Off" Author="x" PatchVer="1.0" AppVer="01.07" AppElf="eboot.bin">
    <PatchList><Line Type="bytes32" Address="0x00402000" Value="0x12345678"/></PatchList>
  </Metadata>
  <Metadata Title="Concrete Genie" Name="Mask" Author="x" PatchVer="1.0" AppVer="01.07" AppElf="eboot.bin" isEnabled="true">
    <PatchList><Line Type="mask" Value="90 ?? 90" Offset="0"/></PatchList>
  </Metadata>
  <Metadata Title="Concrete Genie" Name="Old" Author="x" PatchVer="1.0" AppVer="01.00" AppElf="eboot.bin" isEnabled="true">
    <PatchList><Line Type="bytes" Address="0x00403000" Value="90"/></PatchList>
  </Metadata>
</Patch>"""


RULES = '<Patch>' + ''.join(
    f'<Metadata Name="{name}" Note="{note}" AppVer="01.00" AppElf="eboot.bin" isEnabled="{enabled}"/>'
    for name, note, enabled in (
        ('Bug Fix - Texture Corruption Fix', '', 'true'),
        ('Skip Videos', '', 'true'),
        ('Resolution Patch - 720p', '', 'false'),
        ('Resolution Patch - 4K', 'Requires setting DMEM to 6144 MB.', 'false'),
        ('Frame Rate Patch - 120 FPS', 'Requires setting VBlank to 120 FPS.', 'false'))) + '</Patch>'


class ExternalPatchTests(unittest.TestCase):
    def test_selection_and_unsupported_lines(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            (folder / 'extra.xml').write_text(EXTERNAL)
            (folder / 'other.xml').write_text(EXTERNAL.replace('CUSA11834', 'CUSA99999'))
            (folder / 'broken.xml').write_text('<Patch>')
            found = external_patches(folder, '01.07', GENIE, GENIE_IDS)
            self.assertEqual([key for key, _, _ in found],
                             ['extra.xml/On', 'extra.xml/Off', 'extra.xml/Mask'])
            # The file's isEnabled; the mask patch is skipped as a whole.
            writes = compile_external(external_selection(found, None), SEGMENTS)
            self.assertEqual(writes, [(0x1000, bytes.fromhex('9090'))])
            config = folder / 'patches.json'
            config.write_text('{"enabled": ["extra.xml/Off"], "disabled": ["extra.xml/On"]}')
            writes = compile_external(external_selection(found, config), SEGMENTS)
            self.assertEqual(writes, [(0x2000, (0x12345678).to_bytes(4, 'little'))])

    def test_built_in_file_is_not_external(self):
        self.assertEqual(external_patches(GENIE.parent, '01.07', GENIE, GENIE_IDS), [])


class GameProfileTests(unittest.TestCase):
    def test_profiles_by_title_id(self):
        for title in GENIE_IDS:
            self.assertEqual(game_profile(title)[1:3], (GENIE, '01.00'))
            self.assertEqual(game_profile(title, '01.07')[1:3], (GENIE, '01.07'))
            self.assertIsNone(game_profile(title, '01.03'))  # a version nobody analysed
        self.assertIsNone(game_profile('CUSA99999'))
        self.assertIsNone(game_profile(None))

    def test_genie_defaults_and_extras(self):
        fixes = ['Index writer stack frame', 'Keep loaded reflections']
        pool = 'Render target pool 512 MB'
        for version in VERSIONS:
            self.assertEqual(selected_patches(GENIE, version, ''), fixes)
            self.assertEqual(selected_patches(GENIE, version, f'{pool}; {fixes[0]}'), [*fixes, pool])
            # The launcher's selection is exact: unchecked defaults stay off.
            self.assertEqual(selected_patches(GENIE, version, fixes[1], only=True), [fixes[1]])
            self.assertEqual(selected_patches(GENIE, version, '', only=True), [])
        self.assertEqual(selected_patches(GENIE, '01.03', ''), [])

    def test_eboot_build_check(self):
        from patches import eboot_matches
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'eboot.bin').write_bytes(b'another build')
            for version in VERSIONS:
                self.assertFalse(eboot_matches(folder, game_profile('CUSA11834', version)))
            known = hashlib.sha256(b'another build').hexdigest()
            self.assertTrue(eboot_matches(folder, (GENIE_IDS, GENIE, '01.00', known)))
            self.assertTrue(eboot_matches(folder, None))  # no profile: nothing to check

    def test_genie_patches_compile(self):
        for version in VERSIONS:
            names = [m.get('Name') for m in ET.parse(GENIE).getroot().iter('Metadata') if m.get('AppVer') == version]
            self.assertEqual(len(names), 3)
            self.assertTrue(compile_patches(GENIE, names, version, SEGMENTS))
            with self.assertRaises(ValueError):  # an address outside the eboot
                compile_patches(GENIE, names, version, [(0, 0x1000)])

    def test_genie_requirements(self):
        for version in VERSIONS:
            self.assertEqual(patch_requirements(GENIE, ['Render target pool 512 MB'], version), (5056 + 2048, None))
            self.assertEqual(patch_requirements(GENIE, ['Keep loaded reflections'], version), (None, None))


class PatchRuleTests(unittest.TestCase):
    """Rules of the patch format that Concrete Genie's own file does not use."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.xml = Path(folder.name) / 'rules.xml'
        self.xml.write_text(RULES)

    def test_resolution_patch_replaces_texture_fix(self):
        self.assertEqual(selected_patches(self.xml, '01.00', ''),
                         ['Bug Fix - Texture Corruption Fix', 'Skip Videos'])
        self.assertEqual(selected_patches(self.xml, '01.00', 'Resolution Patch - 4K'),
                         ['Skip Videos', 'Resolution Patch - 4K'])
        with self.assertRaises(ValueError):
            selected_patches(self.xml, '01.00', 'Resolution Patch - 4K;Resolution Patch - 720p')

    def test_requirements_from_patch_notes(self):
        # Notes ask for extra direct memory (shadPS4 "DMEM") and a VBlank rate.
        self.assertEqual(patch_requirements(self.xml, ['Resolution Patch - 4K', 'Skip Videos'], '01.00'),
                         (5056 + 6144, None))
        self.assertEqual(patch_requirements(self.xml, ['Frame Rate Patch - 120 FPS'], '01.00'), (None, 120))
        self.assertEqual(patch_requirements(self.xml, [], '01.00'), (None, None))


if __name__ == '__main__':
    unittest.main()
