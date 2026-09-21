from __future__ import annotations

import argparse
import csv
import json
import random
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import torch

from bert_vocab_common import Encoder, Head, load_head, read_jsonl, save_head


REPORT_FIELDS = [
    "surface", "train", "test", "classes", "old_correct", "old_total",
    "new_correct", "new_total", "old_accuracy", "new_accuracy",
    "observed_correct", "observed_total", "observed_accuracy",
    "new_comparable_correct", "new_comparable_total", "new_comparable_accuracy",
    "old_missing_classes", "old_missing_examples",
]


def accuracy(
    head: Head, vectors: np.ndarray, labels: list[str], count_unknown_as_wrong: bool = False
) -> tuple[int, int]:
    index = {label: i for i, label in enumerate(head.classes)}
    valid = [(vector, index[label]) for vector, label in zip(vectors, labels) if label in index]
    if not valid:
        return 0, 0
    x_values = np.stack([vector for vector, _ in valid])
    y_values = np.asarray([label for _, label in valid])
    total = len(labels) if count_unknown_as_wrong else len(y_values)
    return int((head.predict(x_values) == y_values).sum()), total


def evaluation_metadata(
    head: Head, vectors: np.ndarray, labels: list[str], train_total: int, seed: int
) -> dict:
    predictions = [head.classes[index] for index in head.predict(vectors)]
    per_class = {}
    f1_scores = []
    for label in head.classes:
        indexes = [i for i, expected in enumerate(labels) if expected == label]
        true_positive = sum(predictions[i] == label for i in indexes)
        predicted_total = sum(predicted == label for predicted in predictions)
        precision = true_positive / predicted_total if predicted_total else 0.0
        recall = true_positive / len(indexes) if indexes else None
        f1 = (
            2 * precision * recall / (precision + recall)
            if recall is not None and precision + recall
            else 0.0
        )
        if indexes:
            f1_scores.append(f1)
        per_class[label] = {
            "correct": true_positive,
            "total": len(indexes),
            "precision": precision,
            "recall": recall,
            "f1": f1,
        }
    correct = sum(predicted == expected for predicted, expected in zip(predictions, labels))
    return {
        "format_version": 1,
        "accuracy": correct / len(labels) if labels else None,
        "macro_f1": sum(f1_scores) / len(f1_scores) if f1_scores else None,
        "correct": correct,
        "evaluation_samples": len(labels),
        "training_samples": train_total,
        "per_class": per_class,
        "split_policy": "dataset_train_test_files; use work-level separation when preparing data",
        "random_seed": seed,
        "evaluated_at_utc": datetime.now(timezone.utc).isoformat(),
    }


def train_layer(
    vectors: np.ndarray, labels: list[str], classes: list[str], epochs: int, learning_rate: float
) -> torch.nn.Linear:
    class_index = {label: i for i, label in enumerate(classes)}
    x_values = torch.tensor(vectors, dtype=torch.float32)
    y_values = torch.tensor([class_index[label] for label in labels], dtype=torch.long)
    layer = torch.nn.Linear(x_values.shape[1], len(classes))
    counts = torch.bincount(y_values, minlength=len(classes)).float()
    criterion = torch.nn.CrossEntropyLoss(weight=counts.sum() / (len(classes) * counts))
    optimizer = torch.optim.AdamW(layer.parameters(), lr=learning_rate, weight_decay=1e-4)
    for _ in range(epochs):
        optimizer.zero_grad()
        loss = criterion(layer(x_values), y_values)
        loss.backward()
        optimizer.step()
    return layer


def layer_to_head(layer: torch.nn.Linear, classes: list[str]) -> Head:
    return Head(
        layer.weight.detach().numpy().copy(),
        layer.bias.detach().numpy().copy(),
        classes,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description="語彙別VHEDを学習し現行ヘッドと比較します。")
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--model-dir", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--epochs", type=int, default=300)
    parser.add_argument("--lr", type=float, default=0.01)
    parser.add_argument("--seed", type=int, default=20260903)
    args = parser.parse_args()

    random.seed(args.seed)
    np.random.seed(args.seed)
    torch.manual_seed(args.seed)
    encoder = Encoder(args.model_dir)
    rows = {
        "train": list(read_jsonl(args.data / "train.jsonl")),
        "test": list(read_jsonl(args.data / "test.jsonl")),
    }
    encoded = {split: defaultdict(list) for split in rows}
    skipped = []
    for split, items in rows.items():
        for row in items:
            vector = encoder.encode_target(row["words"], row["surface"])
            if vector is None:
                skipped.append((split, row["id"], row["surface"], "target_not_single_unique_wordpiece"))
            else:
                encoded[split][row["surface"]].append(
                    (vector, row["label"], row["id"], row.get("observed", ""))
                )

    args.out.mkdir(parents=True, exist_ok=True)
    report = []
    for surface in sorted(encoded["train"]):
        train = encoded["train"][surface]
        test = encoded["test"].get(surface, [])
        classes = sorted({label for _, label, _, _ in train})
        if len(classes) < 2 or not test:
            continue

        train_vectors = np.stack([vector for vector, _, _, _ in train])
        train_labels = [label for _, label, _, _ in train]
        test_vectors = np.stack([vector for vector, _, _, _ in test])
        test_labels = [label for _, label, _, _ in test]
        observed = [reading for _, _, _, reading in test]

        layer = train_layer(train_vectors, train_labels, classes, args.epochs, args.lr)
        new_head = layer_to_head(layer, classes)

        old_path = args.model_dir / f"head_{surface}.bin"
        old_head = load_head(old_path) if old_path.exists() else None
        # A class absent from the old head is not "non-comparable": at runtime
        # it can never be predicted and must count as an error.
        old_ok, old_total = accuracy(old_head, test_vectors, test_labels, True) if old_head else (0, len(test_labels))
        old_missing = sorted(set(test_labels) - set(old_head.classes)) if old_head else sorted(set(test_labels))
        old_missing_examples = sum(label in old_missing for label in test_labels)
        new_ok, new_total = accuracy(new_head, test_vectors, test_labels)
        new_head.metadata = evaluation_metadata(
            new_head, test_vectors, test_labels, len(train_labels), args.seed
        )
        new_head.metadata["surface"] = surface
        new_head.metadata["model_role"] = "held_out_evaluation_head"
        save_head(args.out / f"head_{surface}.bin", new_head)
        observed_pairs = [(value, label) for value, label in zip(observed, test_labels) if value]
        observed_ok = sum(value == label for value, label in observed_pairs)
        predictions = [classes[index] for index in new_head.predict(test_vectors)]
        comparable = [(prediction, value, label) for prediction, value, label in zip(predictions, observed, test_labels) if value]
        comparable_ok = sum(prediction == label for prediction, _, label in comparable)
        item = {
            "surface": surface,
            "train": len(train),
            "test": len(test),
            "classes": "/".join(classes),
            "old_correct": old_ok,
            "old_total": old_total,
            "new_correct": new_ok,
            "new_total": new_total,
            "old_accuracy": old_ok / old_total if old_total else None,
            "new_accuracy": new_ok / new_total if new_total else None,
            "observed_correct": observed_ok,
            "observed_total": len(observed_pairs),
            "observed_accuracy": observed_ok / len(observed_pairs) if observed_pairs else None,
            "new_comparable_correct": comparable_ok,
            "new_comparable_total": len(comparable),
            "new_comparable_accuracy": comparable_ok / len(comparable) if comparable else None,
            "old_missing_classes": "/".join(old_missing),
            "old_missing_examples": old_missing_examples,
        }
        report.append(item)
        print(json.dumps(item, ensure_ascii=False))

        all_rows = train + test
        all_vectors = np.stack([vector for vector, _, _, _ in all_rows])
        all_labels = [label for _, label, _, _ in all_rows]
        final_layer = train_layer(all_vectors, all_labels, classes, args.epochs, args.lr)
        final_head = layer_to_head(final_layer, classes)
        final_head.metadata = dict(new_head.metadata)
        final_head.metadata.update({
            "model_role": "final_head_trained_on_train_and_test",
            "training_samples": len(all_labels),
            "evaluation_note": "metrics are from the held-out head before final retraining",
        })
        save_head(args.out / "final_heads" / f"head_{surface}.bin", final_head)

    with (args.out / "comparison.tsv").open("w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=REPORT_FIELDS, delimiter="\t")
        writer.writeheader()
        writer.writerows(report)
    with (args.out / "skipped.tsv").open("w", encoding="utf-8-sig", newline="") as stream:
        csv.writer(stream, delimiter="\t").writerows(
            [("split", "id", "surface", "reason"), *skipped]
        )

    if not report:
        print("No trainable surfaces: each surface needs at least two readings and test examples.")


if __name__ == "__main__":
    main()
