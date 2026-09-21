from __future__ import annotations

import json
import struct
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import onnxruntime as ort


def kata(text: str) -> str:
    text = (text or "").strip().rstrip("?？")
    return "".join(chr(ord(c) + 0x60) if "ぁ" <= c <= "ゖ" else c for c in text)


class WordPiece:
    def __init__(self, path: Path):
        self.tokens = path.read_text(encoding="utf-8").splitlines()
        self.ids = {token: i for i, token in enumerate(self.tokens)}
        self.unk = self.ids["[UNK]"]

    def token_id(self, token: str) -> int:
        return self.ids.get(token, self.unk)

    def tokenize_word(self, word: str) -> list[int]:
        if len(word) > 100:
            return [self.unk]
        result: list[int] = []
        start = 0
        while start < len(word):
            end = len(word)
            found = None
            while end > start:
                piece = word[start:end]
                if start:
                    piece = "##" + piece
                if piece in self.ids:
                    found = self.ids[piece]
                    break
                end -= 1
            if found is None:
                return [self.unk]
            result.append(found)
            start = end
        return result


class Encoder:
    def __init__(self, model_dir: Path):
        self.wp = WordPiece(model_dir / "vocab.txt")
        self.session = ort.InferenceSession(
            str(model_dir / "bert_encoder.onnx"), providers=["CPUExecutionProvider"]
        )
        self.cls = self.wp.token_id("[CLS]")
        self.sep = self.wp.token_id("[SEP]")

    def encode_target(self, words: list[str], surface: str) -> np.ndarray | None:
        surface_id = self.wp.token_id(surface)
        if surface_id == self.wp.unk:
            return None
        ids = [self.cls]
        positions: list[int] = []
        for word in words:
            pieces = self.wp.tokenize_word(word)
            if word == surface and pieces == [surface_id]:
                positions.append(len(ids))
            ids.extend(pieces)
        ids.append(self.sep)
        if len(positions) != 1:
            return None
        values = np.asarray([ids], dtype=np.int64)
        hidden = self.session.run(
            None, {"input_ids": values, "attention_mask": np.ones_like(values)}
        )[0]
        return np.asarray(hidden[0, positions[0]], dtype=np.float32)


@dataclass
class Head:
    weight: np.ndarray
    bias: np.ndarray
    classes: list[str]
    metadata: dict | None = None

    def predict(self, vectors: np.ndarray) -> np.ndarray:
        return np.argmax(vectors @ self.weight.T + self.bias, axis=1)


def load_head(path: Path) -> Head:
    data = memoryview(path.read_bytes())
    if data[:4].tobytes() != b"VHED":
        raise ValueError(f"invalid VHED: {path}")
    hidden, nclasses = struct.unpack_from("<ii", data, 4)
    offset = 12
    count = hidden * nclasses
    weight = np.frombuffer(data[offset : offset + count * 4], dtype="<f4").copy()
    weight = weight.reshape(nclasses, hidden)
    offset += count * 4
    bias = np.frombuffer(data[offset : offset + nclasses * 4], dtype="<f4").copy()
    offset += nclasses * 4
    classes = []
    for _ in range(nclasses):
        length = struct.unpack_from("<i", data, offset)[0]
        offset += 4
        classes.append(data[offset : offset + length].tobytes().decode("utf-8"))
        offset += length
    metadata = None
    if len(data) >= offset + 8 and data[offset : offset + 4].tobytes() == b"META":
        length = struct.unpack_from("<I", data, offset + 4)[0]
        offset += 8
        if len(data) < offset + length:
            raise ValueError(f"truncated VHED metadata: {path}")
        metadata = json.loads(data[offset : offset + length].tobytes().decode("utf-8"))
    return Head(weight, bias, classes, metadata)


def save_head(path: Path, head: Head) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    weight = np.asarray(head.weight, dtype="<f4")
    bias = np.asarray(head.bias, dtype="<f4")
    with path.open("wb") as stream:
        stream.write(b"VHED")
        stream.write(struct.pack("<ii", weight.shape[1], weight.shape[0]))
        stream.write(weight.tobytes(order="C"))
        stream.write(bias.tobytes(order="C"))
        for label in head.classes:
            raw = label.encode("utf-8")
            stream.write(struct.pack("<i", len(raw)))
            stream.write(raw)
        if head.metadata is not None:
            raw = json.dumps(
                head.metadata, ensure_ascii=False, sort_keys=True, separators=(",", ":")
            ).encode("utf-8")
            stream.write(b"META")
            stream.write(struct.pack("<I", len(raw)))
            stream.write(raw)


def read_jsonl(path: Path):
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.strip():
            yield json.loads(line)
