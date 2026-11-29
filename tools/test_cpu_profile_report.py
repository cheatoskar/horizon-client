"""Tests for cpu_profile_report.py without the game files: a tiny map, a TMNF profile, time under d3d9 given to the
game function that called it, spikes, ctor names."""
import json
import tempfile
import unittest
from pathlib import Path

import cpu_profile_report as R

MAP = """ GbxGame

 Preferred load address is 00400000

  Address         Publics by Value              Rva+Base       Lib:Object

 0001:00100000       ?RenderZone@CHmsViewport@@IAEXPAVCHmsZone@@@Z 00501000 f hms.obj
 0001:00101000       ??0CTrackManiaIntro@@QAE@PAVCGameCtnApp@@@Z 00502000 f tm.obj
 0001:00102000       ?Step@CSceneVehicle@@QAEXXZ 00503000 f scene.obj
"""


class Report(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        (self.dir / "tmnf").mkdir()
        (self.dir / "tmnf" / "TmForever.map").write_text(MAP, encoding="latin-1")
        head = "t_s,frame_ms,module,offset" + "".join(f",c{i}_module,c{i}_offset" for i in range(1, 9))
        rows = [head]
        for i in range(60):  # 60 % in RenderZone itself
            rows.append(f"{i * 0.001:.4f},16.0,TmForever.exe,00101010" + ",," * 8)
        for i in range(30):  # 30 % in d3d9, called from CSceneVehicle::Step
            rows.append(f"{0.06 + i * 0.001:.4f},16.0,d3d9.dll,00051230,TmForever.exe,00103020" + ",," * 7)
        for i in range(10):  # TMVS's Reset handler compiling a shader: d3dcompiler called by TMVibrantShaders.dll, under the game
            rows.append(f"{0.08 + i * 0.0001:.4f},16.0,d3dcompiler_47.dll,00012000,TMVibrantShaders.dll,00034000,TmForever.exe,00103020" + ",," * 6)
        for i in range(10):  # 10 % in a spike, in the intro's constructor
            rows.append(f"{0.09 + i * 0.001:.4f},80.0,TmForever.exe,00102004" + ",," * 8)
        self.samples = self.dir / "x_cpuprofile_samples.csv"
        self.samples.write_text("\r\n".join(rows) + "\r\n", encoding="utf-8")
        (self.dir / "x_cpuprofile.json").write_text(json.dumps({"frames": 10, "seconds": 0.2, "spike_ms": 50, "exe_timestamp": "4d431494"}))

    def test_tables(self):
        R.main([str(self.samples), "--bin", str(self.dir)])
        text = (self.dir / "x_cpuprofile_report.txt").read_text(encoding="utf-8")
        self.assertIn("average frame 20.0 ms", text)
        self.assertRegex(text, r"CHmsViewport::RenderZone\s+TmForever.exe\s+54.5\s+10.91")
        self.assertRegex(text, r"d3d9.dll\s+d3d9.dll\s+27.3")                       # self: in d3d9
        self.assertRegex(text, r"CSceneVehicle::Step\s+TmForever.exe\s+36.4\s+7.27")  # including calls: its caller
        self.assertIn("CTrackManiaIntro::CTrackManiaIntro", text)
        self.assertIn("Frames over 50 ms (10 samples)", text)
        # who asked: the d3dcompiler time belongs to TMVS, the d3d9 time to the game function
        self.assertRegex(text, r"TMVibrantShaders.dll\s+TMVibrantShaders.dll\s+9.1")

    def test_demangle(self):
        self.assertEqual(R.demangle("?Step@CSceneVehicle@@QAEXXZ"), "CSceneVehicle::Step")
        self.assertEqual(R.demangle("??1CHmsZone@@UAE@XZ"), "CHmsZone::~CHmsZone")
        self.assertEqual(R.demangle("_main"), "main")


if __name__ == "__main__":
    unittest.main()
