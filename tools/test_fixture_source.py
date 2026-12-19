import hashlib
from pathlib import Path
import tempfile
import unittest

from fixture_source import Boundary, ExtractionError, SourceExtractor, decode_source


class FixtureSourceTests(unittest.TestCase):
    def test_fake_boundaries(self):
        for fake in ['// void f() {}', '/* void f() {} */', '"void f() {}"', '// x\\\\\nvoid f() {}']:
            with self.assertRaises(ExtractionError):
                SourceExtractor(fake, ['f']).function('f', 'void f() {')
        with self.assertRaises(ExtractionError):
            SourceExtractor('/* // marker */', ['f']).position(Boundary('// marker'), label='test')

    def test_unique_region_and_hash(self):
        source = "alpha\nbeta\ngamma\n"
        extractor = SourceExtractor(source, ["body"])
        item = extractor.region("body", Boundary("beta\n"), Boundary("gamma\n"))
        self.assertEqual(item.text, "beta\n")
        self.assertEqual(item.sha256, hashlib.sha256(b"beta\n").hexdigest())
        self.assertEqual(extractor.finish(), {"body": item})
        self.assertEqual(extractor.metadata()["body"]["characters"], 5)

    def test_unapproved_body_rejected(self):
        extractor = SourceExtractor("modified", ["status"])
        extractor.add("status", 0, 8)
        with self.assertRaises(ExtractionError):
            extractor.finish("expiry_after")

    def test_unknown_and_duplicate_names_are_rejected(self):
        extractor = SourceExtractor("abcdef", ["body"])
        with self.assertRaises(ExtractionError):
            extractor.add("unknown", 0, 1)
        extractor.add("body", 0, 1)
        with self.assertRaises(ExtractionError):
            extractor.add("body", 1, 2)

    def test_missing_allowlist_entry_is_rejected(self):
        extractor = SourceExtractor("abcdef", ["body", "other"])
        extractor.add("body", 0, 1)
        with self.assertRaises(ExtractionError):
            extractor.finish()

    def test_missing_and_duplicate_boundaries_are_rejected(self):
        with self.assertRaises(ExtractionError):
            SourceExtractor("abcdef", ["body"]).position(Boundary("missing"), label="test")
        with self.assertRaises(ExtractionError):
            SourceExtractor("x x", ["body"]).position(Boundary("x"), label="test")

    def test_known_duplicate_requires_explicit_count_and_occurrence(self):
        extractor = SourceExtractor("x x", ["body"])
        position = extractor.position(Boundary("x", occurrence=1, expected=2), label="test")
        self.assertEqual(position, 2)
        with self.assertRaises(ExtractionError):
            extractor.position(Boundary("x", occurrence=2, expected=2), label="test")

    def test_empty_reversed_and_out_of_range_spans_are_rejected(self):
        extractor = SourceExtractor("abcdef", ["body"])
        for start, end in ((1, 1), (3, 2), (-1, 2), (0, 99)):
            with self.subTest(start=start, end=end), self.assertRaises(ExtractionError):
                extractor.add("body", start, end)

    def test_function_ignores_braces_in_literals_and_comments(self):
        source = 'void f() { const char* s="}"; // }\n /* { */ if (true) { } }\n'
        extractor = SourceExtractor(source, ["function"])
        item = extractor.function("function", "void f() {")
        self.assertEqual(item.text, source.rstrip("\n"))

    def test_function_rejects_duplicate_signature_unclosed_and_raw_string(self):
        with self.assertRaises(ExtractionError):
            SourceExtractor("void f() {} void f() {}", ["f"]).function("f", "void f() {")
        with self.assertRaises(ExtractionError):
            SourceExtractor("void f() {", ["f"]).function("f", "void f() {")
        with self.assertRaises(ExtractionError):
            SourceExtractor('void f() { auto s=R"(})"; }', ["f"]).function("f", "void f() {")

    def test_decode_rejects_bare_cr_and_invalid_utf8(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bare_cr = root / "bare-cr.cpp"
            bare_cr.write_bytes(b"a\rb")
            with self.assertRaises(ExtractionError):
                decode_source(bare_cr)
            invalid = root / "invalid.cpp"
            invalid.write_bytes(b"\xff")
            with self.assertRaises(UnicodeDecodeError):
                decode_source(invalid)
            valid = root / "valid.cpp"
            valid.write_bytes(b"a\r\nb\n")
            self.assertEqual(decode_source(valid), "a\nb\n")


if __name__ == "__main__":
    unittest.main()
