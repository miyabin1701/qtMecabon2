# JSUT reading regression

This standalone tool compares the pronunciation produced by the release-test MeCab
dictionary with the manually annotated JSUT BASIC5000 `text_level0` / `kana_level0`
pairs. It does not modify a dictionary, context database, or training corpus.

## Run

```powershell
python jsut_regression.py
python jsut_regression.py --surface 大
```

Defaults point to the local paths currently used by qtMecabon2. Override them with
`--jsut-root`, `--release`, or `--output-dir` when necessary.

Results are appended to `work/jsut_regression/jsut_results.sqlite`. Mismatches for
each run are also written to a UTF-8 BOM TSV file. Repeating a run with the same
surface filter classifies changed results as `improved`, `regressed`, or `unchanged`.
When `--surface` is specified, `target_check` and `target_tokens` help separate a
likely target-word error from an unrelated mismatch elsewhere in the sentence.

## Feedback queue

Every run also updates `work/jsut_regression/jsut_feedback.tsv`. This is a stable,
UTF-8 BOM, Excel-editable review queue. The five columns at the left are for manual
feedback and are preserved on later runs:

- `確認`: `未確認`, `確認済`, or `保留`
- `対応先`: `辞書`, `DB`, `コーパス`, `対象外`, or `保留`
- `正解読み`: the reading that should be produced
- `適用条件`: surrounding POS/surface/context needed for a DB rule
- `作業メモ`: reason, false-positive note, or follow-up

Automatic columns show the complete source sentence, JSUT reading, current MeCab
reading, compact difference, target morphemes, unknown words, and change from the
previous comparable run. With `--surface`, likely target-reading errors are sorted
first, followed by unknown words and mismatches elsewhere in the sentence. A corpus
entry should be made only after the complete sentence reading has been reviewed.

## Balanced multi-reading corpus

`export_multiread_corpus.py` extracts examples for the enabled multi-reading surfaces
in `nbest_training.sqlite`. It accepts only sentences whose complete MeCab
pronunciation matches JSUT `kana_level0`, requires exact token-surface matches, and
uses only readings already present in the audited vocabulary list. A surface is
exported only when at least two readings have enough examples.

```powershell
python export_multiread_corpus.py --dry-run
python export_multiread_corpus.py
```

For each surface, reading counts are balanced, at least one example per reading is
reserved as holdout, and duplicate blocks already present in `corpus_large`,
`mycorpus*.txt`, or `autocorpus*.txt` are omitted. Output is kept separate as
`work/seed/autocorpus_jsut.txt`; the build process automatically includes this file.
The selection report and holdout sentences are written under
`work/jsut_regression`. Rebuild the dictionary and evaluate the holdout set before
accepting the trained model.

## ContextReadingDb evaluation

`evaluate_context_db.py` mirrors the ContextReadingDb link/confidence lookup and
compares complete JSUT sentence readings before and after DB correction.

```powershell
python evaluate_context_db.py
python evaluate_context_db.py --db work\jsut_regression\context_reading_candidate.sqlite
```

The TSV report lists every DB-hit sentence as `improved`, `regressed`, or
`unchanged`, together with the responsible rule IDs. This evaluates
ContextReadingDb itself; hard-coded guards and BERT decisions that run before the
DB in the application may suppress some reported hits.

## Scope

The first version evaluates the pronunciation field emitted by the current MeCab
system dictionary. It detects dictionary, segmentation, unknown-word, and basic
reading changes. It does not yet execute qtMecabon2's post-processing layers such as
context-reading correction, numeric normalization, or TTS-specific transformations.
`target_check=mismatch_candidate` is a triage hint, not an automatic correction:
a compound emitted as one large MeCab token can still be flagged because of a
difference outside the requested surface.

JSUT-label data has its own licenses. See `LICENCE.txt` in the downloaded repository.
