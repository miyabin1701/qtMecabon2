"""MeCab / Juman++ / Sudachi simple comparison GUI.

The analyzers receive the original UTF-8 text on stdin. Their stdout is shown
without imposing a qtMecabon2-specific protocol and can be saved as UTF-8.
"""

from __future__ import annotations

import argparse
import datetime as dt
import difflib
import os
import shlex
import subprocess
import sys
import time
from pathlib import Path
import tkinter as tk
from tkinter import filedialog, messagebox, ttk


HERE = Path(__file__).resolve().parent
PROJECT_ROOT = HERE.parents[1]
DEFAULT_MECAB = PROJECT_ROOT / "build-qtMecabon2-Desktop_Qt_6_5_2_MSVC2019_64bit-Debug/mecab.exe"
DEFAULT_MECAB_DIC = PROJECT_ROOT / "work/final"
DEFAULT_MECAB_RC = DEFAULT_MECAB_DIC / "mecabrc"
DEFAULT_JUMAN = PROJECT_ROOT / "jumanpp/jumanpp_v2.exe"
DEFAULT_JUMAN_CONFIG = PROJECT_ROOT / "jumanpp/libexec/jumandic.conf"
DEFAULT_PYTHON = Path(sys.executable)


def decode_output(data: bytes) -> str:
    for encoding in ("utf-8", "cp932"):
        try:
            return data.decode(encoding)
        except UnicodeDecodeError:
            pass
    return data.decode("utf-8", errors="replace")


def run_analyzer(name: str, command: list[str], text: str, timeout: int = 30) -> str:
    executable = Path(command[0])
    if not executable.is_file():
        return f"[ERROR] {name} executable not found:\n{executable}\n"

    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    env = os.environ.copy()
    # Windows Python otherwise decodes redirected stdin using the active ANSI
    # code page.  Sudachi must receive the UTF-8 bytes written below as UTF-8.
    env["PYTHONUTF8"] = "1"
    env["PYTHONIOENCODING"] = "utf-8"
    started = time.perf_counter()
    try:
        completed = subprocess.run(
            command,
            input=(text.rstrip("\r\n") + "\n").encode("utf-8"),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            creationflags=flags,
            env=env,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return f"[ERROR] {name} timed out after {timeout} seconds.\n"
    except OSError as exc:
        return f"[ERROR] {name} could not start: {exc}\n"

    elapsed_ms = (time.perf_counter() - started) * 1000.0
    stdout = decode_output(completed.stdout).rstrip()
    stderr = decode_output(completed.stderr).rstrip()
    parts = [f"[{name}] exit={completed.returncode} elapsed={elapsed_ms:.1f} ms"]
    parts.append(stdout if stdout else "(stdout is empty)")
    if stderr:
        parts.extend(("", "[stderr]", stderr))
    return "\n".join(parts) + "\n"


def analyze_all(text: str) -> dict[str, str]:
    return {
        "MeCab": run_analyzer(
            "MeCab",
            [str(DEFAULT_MECAB), "-r", str(DEFAULT_MECAB_RC), "-d", str(DEFAULT_MECAB_DIC)],
            text,
        ),
        "Juman++": run_analyzer(
            "Juman++", [str(DEFAULT_JUMAN), f"--config={DEFAULT_JUMAN_CONFIG}"], text
        ),
        "Sudachi": run_analyzer(
            "Sudachi", [str(DEFAULT_PYTHON), "-m", "sudachipy", "-a"], text
        ),
    }


def format_report(text: str, results: dict[str, str]) -> str:
    lines = ["【原文】", text.rstrip(), ""]
    for name, output in results.items():
        lines.extend((f"========== {name} ==========", output.rstrip(), ""))
    return "\n".join(lines).rstrip() + "\n"


def read_text_auto(path: Path) -> str:
    data = path.read_bytes()
    for encoding in ("utf-8-sig", "utf-8", "cp932"):
        try:
            return data.decode(encoding)
        except UnicodeDecodeError:
            pass
    return data.decode("utf-8", errors="replace")


def to_katakana(value: str) -> str:
    return "".join(chr(ord(ch) + 0x60) if "ぁ" <= ch <= "ゖ" else ch for ch in value)


def parse_tokens(name: str, output: str) -> list[tuple[str, str, bool]]:
    tokens: list[tuple[str, str, bool]] = []
    for line in output.splitlines()[1:]:
        line = line.strip()
        if not line or line == "EOS" or line.startswith("["):
            continue
        try:
            if name == "MeCab":
                surface, features = line.split("\t", 1)
                fields = features.split(",")
                reading = fields[7] if len(fields) > 7 else ""
                tokens.append((surface, to_katakana(reading), False))
            elif name == "Sudachi":
                fields = line.split("\t")
                if len(fields) >= 5:
                    tokens.append((fields[0], to_katakana(fields[4]), "(OOV)" in line))
            elif name == "Juman++":
                fields = shlex.split(line)
                if len(fields) >= 2:
                    tokens.append((fields[0], to_katakana(fields[1]), "未知語:" in line))
        except (ValueError, IndexError):
            continue
    return tokens


def comparison_summary(results: dict[str, str]) -> str:
    parsed = {name: parse_tokens(name, output) for name, output in results.items()}
    lines = ["【自動集計】", "※正解判定ではなく、解析器間の分割・読みの差を集計したものです。", ""]
    for name, tokens in parsed.items():
        oov = sum(1 for _, _, is_oov in tokens if is_oov)
        lines.append(f"{name}: tokens={len(tokens)}  OOV={oov}")

    lines.append("")
    for left, right in (("MeCab", "Juman++"), ("MeCab", "Sudachi"), ("Juman++", "Sudachi")):
        lt = parsed[left]
        rt = parsed[right]
        matcher = difflib.SequenceMatcher(a=[x[0] for x in lt], b=[x[0] for x in rt], autojunk=False)
        aligned: list[tuple[tuple[str, str, bool], tuple[str, str, bool]]] = []
        for block in matcher.get_matching_blocks():
            for offset in range(block.size):
                aligned.append((lt[block.a + offset], rt[block.b + offset]))
        readable = [(a, b) for a, b in aligned if a[1] and b[1]]
        same = sum(1 for a, b in readable if a[1] == b[1])
        rate = (same / len(readable) * 100.0) if readable else 0.0
        lines.extend((
            f"【{left} vs {right}】",
            f"同一表記で整列できたトークン: {len(aligned)}",
            f"読み一致: {same}/{len(readable)} ({rate:.1f}%)",
            "読み相違例（先頭50件）:",
        ))
        differences = [(a, b) for a, b in readable if a[1] != b[1]][:50]
        if differences:
            for a, b in differences:
                lines.append(f"  {a[0]}: {left}={a[1]}  {right}={b[1]}")
        else:
            lines.append("  なし")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def save_batch_comparison(source_path: Path, output_dir: Path, max_chars: int) -> Path:
    text = read_text_auto(source_path)
    if max_chars > 0:
        text = text[:max_chars]
    output_dir.mkdir(parents=True, exist_ok=True)
    results = analyze_all(text)
    (output_dir / "00_原文.txt").write_text(text, encoding="utf-8-sig")
    for index, (name, output) in enumerate(results.items(), start=1):
        (output_dir / f"{index:02d}_{name}.txt").write_text(output, encoding="utf-8-sig")
    report_path = output_dir / "10_全解析比較.txt"
    report_path.write_text(format_report(text, results), encoding="utf-8-sig")
    (output_dir / "11_比較集計.txt").write_text(comparison_summary(results), encoding="utf-8-sig")
    return report_path


class CompareWindow(tk.Tk):
    def __init__(self) -> None:
        super().__init__()
        self.title("形態素解析比較 - MeCab / Juman++ / Sudachi")
        self.geometry("1100x760")
        self.minsize(760, 520)

        input_frame = ttk.LabelFrame(self, text="テキスト原文（加工せず各解析器のstdinへ送信）")
        input_frame.pack(fill=tk.X, padx=8, pady=(8, 4))
        self.input_text = tk.Text(input_frame, height=5, wrap=tk.WORD, undo=True)
        self.input_text.pack(fill=tk.X, padx=6, pady=6)
        self.input_text.insert("1.0", "数も六百を超える。")

        button_frame = ttk.Frame(self)
        button_frame.pack(fill=tk.X, padx=8, pady=4)
        ttk.Button(button_frame, text="3解析器で比較", command=self.compare).pack(side=tk.LEFT)
        ttk.Button(button_frame, text="結果をUTF-8保存", command=self.save).pack(side=tk.LEFT, padx=6)
        ttk.Button(button_frame, text="結果をクリア", command=self.clear).pack(side=tk.LEFT)
        self.status = ttk.Label(button_frame, text="準備完了")
        self.status.pack(side=tk.RIGHT)

        self.notebook = ttk.Notebook(self)
        self.notebook.pack(fill=tk.BOTH, expand=True, padx=8, pady=(4, 8))
        self.outputs: dict[str, tk.Text] = {}
        for name in ("比較一覧", "MeCab", "Juman++", "Sudachi"):
            widget = tk.Text(self.notebook, wrap=tk.NONE, font=("MS Gothic", 10))
            self.notebook.add(widget, text=name)
            self.outputs[name] = widget
        self.last_results: dict[str, str] = {}

    def compare(self) -> None:
        text = self.input_text.get("1.0", "end-1c")
        if not text.strip():
            messagebox.showwarning("入力なし", "解析するテキスト原文を入力してください。", parent=self)
            return
        self.status.configure(text="解析中…")
        self.update_idletasks()
        self.last_results = analyze_all(text)
        report = format_report(text, self.last_results)
        self._set_output("比較一覧", report)
        for name, output in self.last_results.items():
            self._set_output(name, output)
        self.status.configure(text="解析完了")

    def _set_output(self, name: str, value: str) -> None:
        widget = self.outputs[name]
        widget.delete("1.0", tk.END)
        widget.insert("1.0", value)

    def save(self) -> None:
        if not self.last_results:
            messagebox.showinformation("結果なし", "先に解析を実行してください。", parent=self)
            return
        default_name = f"morph_compare_{dt.datetime.now():%Y%m%d_%H%M%S}.txt"
        path = filedialog.asksaveasfilename(
            parent=self,
            title="比較結果を保存",
            defaultextension=".txt",
            initialfile=default_name,
            filetypes=(("UTF-8 text", "*.txt"), ("All files", "*.*")),
        )
        if not path:
            return
        text = self.input_text.get("1.0", "end-1c")
        Path(path).write_text(format_report(text, self.last_results), encoding="utf-8-sig")
        self.status.configure(text=f"保存: {path}")

    def clear(self) -> None:
        self.last_results.clear()
        for widget in self.outputs.values():
            widget.delete("1.0", tk.END)
        self.status.configure(text="クリアしました")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--self-test", action="store_true", help="run a fixed comparison and save UTF-8 output")
    parser.add_argument("--input", type=Path, help="analyze a UTF-8/CP932 text file")
    parser.add_argument("--output-dir", type=Path, help="directory for batch comparison files")
    parser.add_argument("--max-chars", type=int, default=20000, help="maximum source characters (0=all)")
    args = parser.parse_args()
    if args.input:
        output_dir = args.output_dir or (HERE / "results" / dt.datetime.now().strftime("%Y%m%d_%H%M%S"))
        print(save_batch_comparison(args.input, output_dir, args.max_chars))
        return 0
    if args.self_test:
        text = "数も六百を超える。"
        output = HERE / "self_test_result.txt"
        output.write_text(format_report(text, analyze_all(text)), encoding="utf-8-sig")
        print(output)
        return 0
    CompareWindow().mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
