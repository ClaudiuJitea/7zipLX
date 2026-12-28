"""Checks the Nautilus extensions' menus and commands without Nautilus.

Run: python3 -I tests/test_nautilus_extension.py packaging/nautilus/7ziplx.py \\
         [nautilus_extension_host lib7ziplx-nautilus.so]

With the last two arguments the native extension has to offer exactly the same
menu as the Python one for every selection used here.
"""
import importlib.util
import os
import subprocess
import sys
import tempfile
import types
import unittest
from urllib.parse import quote


class FakeMenuItem:
    def __init__(self, name, label, tip=""):
        self.name, self.label, self.tip = name, label, tip
        self.submenu = None
        self.callbacks = []

    def set_submenu(self, menu):
        self.submenu = menu

    def connect(self, signal, callback):
        assert signal == "activate"
        self.callbacks.append(callback)

    def activate(self):
        for callback in self.callbacks:
            callback(self)


class FakeMenu:
    def __init__(self):
        self.items = []

    def append_item(self, item):
        self.items.append(item)


class FakeFile:
    def __init__(self, path):
        self.path = path

    def get_uri(self):
        return "file://" + quote(self.path)

    def get_activation_uri(self):
        return self.get_uri()


def load_extension(path):
    class FakeGObject:
        pass

    class FakeMenuProvider:
        pass

    nautilus = types.SimpleNamespace(MenuItem=FakeMenuItem, Menu=FakeMenu, MenuProvider=FakeMenuProvider)
    gobject = types.SimpleNamespace(GObject=FakeGObject)
    repository = types.ModuleType("gi.repository")
    repository.Nautilus = nautilus
    repository.GObject = gobject
    gi = types.ModuleType("gi")
    gi.repository = repository
    sys.modules["gi"] = gi
    sys.modules["gi.repository"] = repository
    spec = importlib.util.spec_from_file_location("ext7ziplx", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class ExtensionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ext = load_extension(sys.argv[1] if len(sys.argv) > 1 else "packaging/nautilus/7ziplx.py")

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.dir.name, "Downloads")
        os.mkdir(self.root)
        self.launched = []
        self.ext._run = lambda *args: self.launched.append(list(args))
        self.ext._native_installed = lambda: False

    def tearDown(self):
        self.dir.cleanup()

    def touch(self, name):
        path = os.path.join(self.root, name)
        if name.endswith("/"):
            os.makedirs(path, exist_ok=True)
            return path.rstrip("/")
        with open(path, "w") as handle:
            handle.write("x")
        return path

    def menu_for(self, *paths):
        provider = self.ext.SevenZipLXMenu()
        items = provider.get_file_items([FakeFile(p) for p in paths])
        if not items:
            return None
        self.assertEqual(items[0].label, "7-Zip")
        self.compare_native(items[0].submenu.items, paths)
        return {item.label: item for item in items[0].submenu.items}

    def compare_native(self, items, paths):
        if len(sys.argv) < 4:
            return
        stub = os.path.join(self.dir.name, "bin")
        os.makedirs(stub, exist_ok=True)
        program = os.path.join(stub, "7ziplx")
        with open(program, "w") as handle:
            handle.write("#!/bin/sh\n")
        os.chmod(program, 0o755)
        uris = [FakeFile(p).get_uri() + ("/" if os.path.isdir(p) else "") for p in paths]
        result = subprocess.run([sys.argv[2], sys.argv[3], *uris], capture_output=True, text=True,
                                env=dict(os.environ, PATH=stub, G_DEBUG="fatal-warnings", LC_ALL="C.UTF-8"))
        self.assertEqual(result.returncode, 0, result.stderr)
        launched, self.launched = self.launched, []
        expected = [["7-Zip"]]
        for item in items:
            item.activate()
            expected.append([item.label, "7ziplx", *self.launched.pop()])
        self.launched = launched
        self.assertEqual([line.split("\t") for line in result.stdout.splitlines()], expected)

    def test_archive_selection(self):
        deb = self.touch("7ziplx_0.5.0-1_amd64.deb")
        menu = self.menu_for(deb)
        self.assertEqual(list(menu), [
            "Open in 7zipLX", "Extract Files…", "Extract Here", "Extract Here (Smart Folder)",
            "Extract to \"7ziplx__0.5.0-1__amd64/\"", "Test Archive",
            "Add to Archive…", "Add to \"7ziplx__0.5.0-1__amd64.7z\"",
            "Add to \"7ziplx__0.5.0-1__amd64.zip\"", "Add to \"7ziplx__0.5.0-1__amd64.tar.gz\"",
            "Show Hashes…", "Create SHA-256 Checksum File"])
        menu["Extract Here"].activate()
        menu["Extract to \"7ziplx__0.5.0-1__amd64/\""].activate()
        menu["Open in 7zipLX"].activate()
        self.assertEqual(self.launched, [["--extract-here", deb], ["--extract-to-folder", deb], [deb]])

    def test_several_archives(self):
        a = self.touch("a.7z")
        b = self.touch("b.tar.gz")
        menu = self.menu_for(a, b)
        self.assertNotIn("Open in 7zipLX", menu)
        self.assertIn("Extract Each to Its Own Folder", menu)
        self.assertIn("Add to \"Downloads.7z\"", menu)
        menu["Test Archive"].activate()
        self.assertEqual(self.launched, [["--test", a, b]])

    def test_plain_files_only_compress(self):
        a = self.touch("report.txt")
        folder = self.touch("photos/")
        menu = self.menu_for(a, folder)
        self.assertEqual(list(menu), [
            "Add to Archive…", "Add to \"Downloads.7z\"", "Add to \"Downloads.zip\"",
            "Add to \"Downloads.tar.gz\"", "Show Hashes…", "Create SHA-256 Checksum File"])
        menu["Add to \"Downloads.zip\""].activate()
        self.assertEqual(self.launched, [["--compress", "--format", "zip", a, folder]])

    def test_mixed_selection_offers_compress_only(self):
        menu = self.menu_for(self.touch("a.zip"), self.touch("notes.txt"))
        self.assertNotIn("Extract Here", menu)
        self.assertIn("Add to Archive…", menu)

    def test_checksum_lists_can_be_verified(self):
        for name in ("photos.zip.sha256", "SHA256SUMS", "md5sums.txt", "Release.SHA1"):
            path = self.touch(name)
            menu = self.menu_for(path)
            self.assertIn("Verify Checksums", menu, name)
            self.assertNotIn("Create SHA-256 Checksum File", menu)
            self.launched.clear()
            menu["Verify Checksums"].activate()
            self.assertEqual(self.launched, [["--verify", path]])
        self.assertNotIn("Verify Checksums", self.menu_for(self.touch("notes-sha256.txt")))

    def test_names_that_are_hard_to_show(self):
        for name in ("a_b.part1.rar", "disk.7z.001", "x" * 90 + ".tar.gz", ".hidden", "no-extension",
                     "ș" * 60 + ".zip", "quote\".zip", "APP.JAR", "old.r00", "folder.d/"):
            self.assertIsNotNone(self.menu_for(self.touch(name)), name)

    def test_silent_when_the_native_extension_is_installed(self):
        self.ext._native_installed = lambda: True
        provider = self.ext.SevenZipLXMenu()
        self.assertEqual(provider.get_file_items([FakeFile(self.touch("a.zip"))]), [])

    def test_names(self):
        ext = self.ext
        self.assertEqual(ext._folder_name("/x/backup.tar.gz"), "backup")
        self.assertEqual(ext._folder_name("/x/disk.7z.001"), "disk")
        self.assertEqual(ext._folder_name("/x/movie.part1.rar"), "movie")
        self.assertEqual(ext._folder_name("/x/report.v2.zip"), "report.v2")
        self.assertEqual(ext._quick_name([self.touch("data.tar.gz")]), "data.tar")
        self.assertEqual(ext._quick_name([self.touch(".profile")]), ".profile")
        self.assertEqual(ext._quick_name([self.touch("lib.d/")]), "lib.d")
        self.assertFalse(ext._is_archive("/x/setup.exe"))
        self.assertTrue(ext._is_archive("/x/APP.JAR"))

    def test_remote_files_get_no_menu(self):
        class Remote(FakeFile):
            def get_uri(self):
                return "sftp://host/file.zip"
        provider = self.ext.SevenZipLXMenu()
        self.assertEqual(provider.get_file_items([Remote("x")]), [])

    def test_spaces_and_unicode_paths(self):
        path = self.touch("Fotografii vară 2026.zip")
        menu = self.menu_for(path)
        menu["Extract Here"].activate()
        self.assertEqual(self.launched, [["--extract-here", path]])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=1)
