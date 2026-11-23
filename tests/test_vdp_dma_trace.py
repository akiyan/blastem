"""Check the trace against known data and real 68000 instructions."""
import csv
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "blastem"
FIXTURE = ROOT / "mcp/testdata/fixture/build"
ROM = FIXTURE / "blastem-mcp-fixture.bin"


@unittest.skipUnless(CORE.is_file() and ROM.is_file(), "build BlastEM and fixture first")
class VdpDmaTraceTest(unittest.TestCase):
    def test_collision_keeps_existing_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = dict(os.environ, BLASTEM_NO_GUI="1",
                       XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"))
            prior = root / "prior.tsv"
            before = b"previous DMA trace\n"
            prior.write_bytes(before)
            alias_directory = root / "alias"
            alias_directory.mkdir()
            alias = alias_directory / ".." / prior.name
            new = root / "new.tsv"

            def check(event_path, dma_path):
                args = [str(CORE), "-b", "1", "-e", str(event_path), "--vdp-dma-trace", str(dma_path), str(ROM)]
                result = subprocess.run(args, env=env, capture_output=True, timeout=15)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(b"require different file paths", result.stderr)

            check(prior, prior)
            check(alias, prior)
            self.assertEqual(prior.read_bytes(), before)
            check(alias_directory / ".." / new.name, new)
            self.assertFalse(new.exists())

    def test_memory_dma_and_cpu_write(self):
        symbols = {
            fields[2]: int(fields[0], 16)
            for line in (FIXTURE / "symbols.txt").read_text().splitlines()
            if len(fields := line.split()) == 3
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "vdp-dma.tsv"
            env = dict(os.environ, BLASTEM_NO_GUI="1",
                       XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"))
            args = [str(CORE), "-b", "20", "--vdp-dma-trace", str(path), str(ROM)]
            subprocess.run(args, env=env, check=True, capture_output=True, timeout=15)
            with path.open(newline="") as stream:
                rows = list(csv.DictReader(stream, delimiter="\t"))

        command, = (row for row in rows if row["event"] == "command")
        self.assertEqual((command["origin"], command["kind"], command["target"]), ("m68k", "memory", "vram"))
        self.assertEqual(int(command["pc"]), symbols["fixture_dma_command"])
        self.assertEqual([int(command[column]) for column in ("address", "increment", "words", "bus_source")],
                         [0x2000, 2, 3, 0xFF0040])
        dma = [row for row in rows if row["id"] == command["id"]][1:]
        self.assertEqual([row["event"] for row in dma],
                         ["first_read", "second_read", "bus_end", "write", "first_write", "write", "write", "complete"])
        first, second = dma[:2]
        for row, address, word in ((first, 0xFF0040, 0xAA55), (second, 0xFF0042, 0x5AA5)):
            self.assertEqual([int(row[column]) for column in ("bus_source", "effective_source", "value")],
                             [address, address, word])
        writes = [row for row in dma if row["event"] == "write"]
        self.assertEqual([(int(row["address"]), int(row["value"])) for row in writes],
                         [(0x2000, 0xAA55), (0x2002, 0x5AA5), (0x2004, 0x1122)])
        self.assertTrue(all(row["bytes"] == "2" and int(row["first_cycle"]) < int(row["cycle"]) for row in writes))
        self.assertLess(int(dma[2]["cycle"]), int(dma[-1]["cycle"]))
        correction, = (row for row in rows if row["value"] == str(0xBEEF))
        self.assertEqual((correction["event"], correction["id"], correction["origin"]), ("write", "0", "m68k"))
        self.assertEqual((int(correction["address"]), int(correction["pc"]), int(correction["bytes"])),
                         (0x2000, symbols["fixture_dma_cpu_write"], 2))
        self.assertGreater(int(correction["cycle"]), int(dma[-1]["cycle"]))
