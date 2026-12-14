#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Regression tests for the publication scanner and source-only save-layout review.
# Uses temporary source fixtures, never game assets or the installed game.
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import legal_scan as scan
import verify_save_layout as layout

ROOT = Path(__file__).resolve().parents[1]
PYTHON = sys.executable
NUMERIC = "\t{1, 2, 3, 4},\n"


class LegalScanTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="openmerc-legal-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def put(self, rel, text):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def fixture(self):
        for rel in (layout.TABLE,) + layout.INPUTS:
            path = self.root / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((ROOT / rel).read_bytes())

    def invoke(self, *args, env=None, script=None):
        command = [PYTHON, "-B", str(script or ROOT / "tools/legal_scan.py"), str(self.root), *args]
        result = subprocess.run(command, capture_output=True, text=True, env=env, timeout=90)
        print(f"CLI exit={result.returncode}: {' '.join(command)}", flush=True)
        return result

    def scan_json(self, *args, env=None):
        # Outside the scanned root: a second call must not scan the previous output.
        with tempfile.TemporaryDirectory(prefix="openmerc-legal-json-") as temp:
            report = Path(temp) / "report.json"
            result = self.invoke(*args, "--json", str(report), env=env)
            return result, json.loads(report.read_text())

    def test_numeric_blocks_once_without_struct_double_classification(self):
        self.put("table.h", NUMERIC * 100 + "\n\nend\n" + NUMERIC * 70 + "\n\n")
        for _ in range(3):
            result, findings = self.scan_json()
            self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
            self.assertEqual([(f["kind"], f["rows"]) for f in findings], [("finding", 100), ("finding", 70)])

    def test_struct_and_macro_reviews_unchanged(self):
        self.put("behavior.h", '{"name", 1, 2, 3},\n' * 100 + "\n" + 'ROW("name", MOVE, 1.0, 2.0)\n' * 100)
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([(f["kind"], f["rows"]) for f in findings], [("review", 100), ("review", 100)])

    def test_mixed_numeric_and_struct_rows_still_form_one_review(self):
        structured = '{"name", 1, 2, 3},\n'
        for text in (structured * 50 + NUMERIC * 50,
                     NUMERIC * 50 + structured * 50,
                     NUMERIC * 25 + structured * 50 + NUMERIC * 25):
            with self.subTest(text_start=text[:24]):
                self.put("mixed.h", text)
                result, findings = self.scan_json()
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual([(f["kind"], f["rows"]) for f in findings], [("review", 100)])

    def test_third_party_is_reported_but_not_failed(self):
        self.put("engine/src/common/crc.c", NUMERIC * 100)
        result, findings = self.scan_json("--verbose")
        self.assertEqual(result.returncode, 0)
        self.assertEqual([f["kind"] for f in findings], ["third-party"])
        self.assertIn("third-party", result.stdout)

    def test_markers_still_fail(self):
        self.put("marker.h", "// " + "FUN_" + "123abc\n")
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 1)
        self.assertEqual([f["kind"] for f in findings], ["marker"])

    def test_document_dump_and_markdown_review_unchanged(self):
        self.put("dump.txt", "1\tvalue\n" * 64)
        self.put("docs/table.md", "| a | b |\n" * 150)
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(sorted((f["kind"], f["rows"]) for f in findings), [("finding", 64), ("review", 150)])

    def test_export_exclusion_still_fails(self):
        self.put(".publish-exclude", "excluded/*\n")
        self.put("excluded/table.h", NUMERIC * 100)
        normal, findings = self.scan_json()
        self.assertEqual(normal.returncode, 0)
        self.assertEqual(findings, [])
        export, findings = self.scan_json("--export")
        self.assertEqual(export.returncode, 1)
        self.assertEqual([f["what"] for f in findings], ["path excluded from publication"])

    def test_actual_review_both_abis_and_repeated_scans(self):
        self.fixture()
        for _ in range(3):
            result, findings = self.scan_json()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            checked = [f for f in findings if f["kind"] == "verified-generated"]
            self.assertEqual(len(checked), 2)
            self.assertEqual([f["rows"] for f in checked], [197, 202])
            self.assertIn("455 entries", result.stdout)
            self.assertEqual(checked[0]["evidence"]["table_sha256"], layout.TABLE_SHA256)
            self.assertEqual(len(checked[0]["evidence"]["commands"]), 2)

    def test_unknown_numeric_table_next_to_reviewed_one_still_fails(self):
        self.fixture()
        self.put("unknown.h", NUMERIC * 100)
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 1)
        self.assertTrue(any(f["kind"] == "verified-generated" for f in findings))
        self.assertTrue(any(f["kind"] == "finding" and f["file"] == "unknown.h" for f in findings))

    def test_any_table_change_fails_closed(self):
        self.fixture()
        original = (ROOT / layout.TABLE).read_text()
        changes = {
            "offset": original.replace("{116, 120, 1, 1}", "{117, 120, 1, 1}"),
            "pointer kind": original.replace("{116, 120, 1, 1}", "{116, 120, 1, 0}"),
            "span": original.replace("{116, 120, 1, 1}", "{116, 120, 2, 1}"),
            "additional array": original + "\n" + NUMERIC * 100,
            "comment only": original + "\n// unreviewed content\n",
        }
        for name, text in changes.items():
            with self.subTest(name=name):
                self.assertNotEqual(text, original)
                self.put(layout.TABLE, text)
                result, findings = self.scan_json()
                self.assertEqual(result.returncode, 1)
                self.assertNotIn("verified-generated", [f["kind"] for f in findings])
                self.assertIn("unreviewed table SHA-256", result.stdout)

    def test_changed_reviewed_file_still_scans_markers(self):
        self.fixture()
        path = self.root / layout.TABLE
        path.write_text(path.read_text() + "\n// " + "FUN_" + "123abc\n")
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 1)
        self.assertTrue(any(f["kind"] == "marker" for f in findings))
        self.assertTrue(any(f["what"] == "source-layout review failed" for f in findings))

    def test_changed_source_type_even_same_size_fails_closed(self):
        self.fixture()
        path = self.root / "game/src/g_local.h"
        original = path.read_text()
        changed = original.replace("int ping;", "float ping;")
        self.assertNotEqual(changed, original)
        path.write_text(changed)
        result, findings = self.scan_json()
        self.assertEqual(result.returncode, 1)
        self.assertIn("source-header fingerprint changed", result.stdout)
        self.assertNotIn("verified-generated", [f["kind"] for f in findings])

    def test_missing_compiler_fails_closed(self):
        self.fixture()
        env = dict(os.environ, PATH="")
        result, findings = self.scan_json(env=env)
        self.assertEqual(result.returncode, 1)
        self.assertIn("compiler not found", result.stdout)
        self.assertNotIn("verified-generated", [f["kind"] for f in findings])

    def test_missing_verifier_fails_closed(self):
        self.fixture()
        # Deliberately standalone scanner: its sibling verifier is absent.
        script = self.put("scanner-only/legal_scan.py", (ROOT / "tools/legal_scan.py").read_text())
        result = self.invoke(script=script, env=dict(os.environ, PYTHONPATH=""))
        self.assertEqual(result.returncode, 1)
        self.assertIn("No module named 'verify_save_layout'", result.stdout)

    def test_unknown_review_record_is_not_an_exemption(self):
        self.fixture()
        code = ("import sys; sys.path.insert(0, sys.argv.pop(1)); import legal_scan; "
                f"legal_scan.REVIEWED_TABLES[{layout.TABLE!r}] = 'unknown-review'; "
                "sys.exit(legal_scan.main())")
        result = subprocess.run([PYTHON, "-B", "-c", code, str(ROOT / "tools"), str(self.root)],
                                capture_output=True, text=True, timeout=90)
        self.assertEqual(result.returncode, 1)
        self.assertIn("unknown reviewed-table record", result.stdout)
        self.assertNotIn("verified-generated", result.stdout)
        print(f"unknown review record: exit={result.returncode}", flush=True)

    def test_unreadable_reviewed_file_fails_closed(self):
        findings = []
        scan.scan_file(self.root, layout.TABLE, 256, findings)
        self.assertEqual([f["kind"] for f in findings], ["finding"])

    def test_real_compiler_rejects_bad_offsets_types_spans_and_abi(self):
        compiler = shutil.which("clang++")
        self.assertIsNotNone(compiler, "install Clang and Linux x86 development headers")
        original = (ROOT / layout.TABLE).read_text()
        variants = [
            original.replace("{116, 120, 1, 1}", "{117, 120, 1, 1}"),
            original.replace("{116, 120, 1, 1}", "{116, 120, 1, 0}"),
            original.replace("{116, 120, 1, 1}", "{116, 120, 2, 1}"),
        ]
        command = [compiler, "--target=i386-pc-linux-gnu", "-x", "c++", "-std=c++17", "-I.", "-fsyntax-only", "-"]
        for text in variants:
            self.assertNotEqual(text, original)
            with self.assertRaises(layout.VerificationError) as caught:
                layout.run_compiler(command, ROOT, layout.assertion_source(text, 4))
            self.assertIn("static assertion failed", str(caught.exception))
            self.assertIn("command failed (1)", str(caught.exception))
            print("real Clang mutation: exit=1 (static assertion failed)", flush=True)
        # A host ABI cannot satisfy the i386 translation unit even with unchanged inputs.
        command[1] = "--target=x86_64-pc-linux-gnu"
        with self.assertRaises(layout.VerificationError) as caught:
            layout.run_compiler(command, ROOT, layout.assertion_source(original, 4))
        self.assertIn("ABI pointer size", str(caught.exception))
        self.assertIn("command failed (1)", str(caught.exception))
        print("real Clang wrong ABI: exit=1 (ABI pointer size)", flush=True)

    def test_real_compiler_rejects_source_layout_drift(self):
        self.fixture()
        path = self.root / "game/src/g_local.h"
        original = path.read_text()
        path.write_text(original.replace("int ping;", "double ping;"))
        compiler = shutil.which("clang++")
        self.assertIsNotNone(compiler)
        command = [compiler, "--target=x86_64-pc-linux-gnu", "-x", "c++", "-std=c++17", "-I.", "-fsyntax-only", "-"]
        with self.assertRaises(layout.VerificationError) as caught:
            layout.run_compiler(command, self.root, layout.assertion_source((ROOT / layout.TABLE).read_text(), 8))
        self.assertIn("static assertion failed", str(caught.exception))
        self.assertIn("command failed (1)", str(caught.exception))
        print("real Clang source drift: exit=1 (static assertion failed)", flush=True)

    def test_standalone_verifier_process_failure_is_failure(self):
        result = subprocess.run([PYTHON, "-B", str(ROOT / "tools/verify_save_layout.py"), str(ROOT),
                                 "--clang", "/bin/false"], capture_output=True, text=True, timeout=90)
        self.assertEqual(result.returncode, 1)
        self.assertIn("command failed (1)", result.stderr)
        print("standalone verifier compiler failure: exit=1", flush=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
