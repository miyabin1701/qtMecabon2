param(
    [Parameter(Mandatory = $true)]
    [string]$SourceDir,

    [string]$OutputZip
)

$ErrorActionPreference = 'Stop'

$sourcePath = (Resolve-Path -LiteralPath $SourceDir).Path.TrimEnd('\', '/')

$cmakeListsPath = Join-Path $sourcePath 'qtMecabon2\CMakeLists.txt'
if (-not [System.IO.File]::Exists($cmakeListsPath)) {
    throw "Cannot determine the application version because CMakeLists.txt is missing: $cmakeListsPath"
}
$cmakeLists = [System.IO.File]::ReadAllText($cmakeListsPath)
$versionMatch = [regex]::Match(
    $cmakeLists,
    'project\s*\(\s*qtMecabon2\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)',
    [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
if (-not $versionMatch.Success) {
    throw "Cannot determine qtMecabon2 version from: $cmakeListsPath"
}
$releaseVersion = $versionMatch.Groups[1].Value
if ([string]::IsNullOrWhiteSpace($OutputZip)) {
    $OutputZip = Join-Path ([System.IO.Directory]::GetParent($sourcePath).FullName) `
        "qtMecabon2-v$releaseVersion-windows-x64.zip"
}
$outputPath = [System.IO.Path]::GetFullPath($OutputZip)

$pythonCommand = Get-Command python -ErrorAction SilentlyContinue
if ($null -eq $pythonCommand) {
    throw 'Python is required to verify that release databases contain no original text.'
}
& $pythonCommand.Source (Join-Path $PSScriptRoot 'sanitize_release_databases.py') --root $sourcePath
if ($LASTEXITCODE -ne 0) {
    throw 'Release database privacy check failed. Run sanitize_release_databases.py --sanitize on the staging directory.'
}

# These read-only databases are part of the standard runtime package.  Refuse
# to create an incomplete ZIP when a build/staging directory is missing one.
$requiredDataFiles = @(
    'dbStatic\jmdict.sqlite',
    'dbStatic\aozora_corpus.sqlite',
    'dbStatic\bert\bert_encoder.onnx',
    'dbStatic\bert\vocab.txt',
    'vvm\README.txt',
    'qtMecabon2\AI.md',
    'qtMecabon2\AI_MISREAD_FIFO_REVIEW.md',
    'qtMecabon2\samples\external_morphology\README.md',
    'qtMecabon2\samples\external_morphology\echo_wakati.py',
    'qtMecabon2\samples\external_morphology\sudachi_wakati.py',
    'tools\nbest_training\README.md',
    'tools\nbest_training\NBEST_DB_WAKATI_README.md',
    'tools\nbest_training\nbest_db_wakati.py',
    'tools\nbest_training\import_misread_nbest.py',
    'tools\nbest_training\export_autocorpus.py',
    'tools\morph_compare\sudachi_wakati.py',
    'tools\morph_compare\SUDACHI_WAKATI_README.md',
    'tools\bert_training\README.md',
    'tools\bert_training\requirements.txt',
    'tools\bert_training\bert_vocab_common.py',
    'tools\bert_training\build_dataset.py',
    'tools\bert_training\train_compare.py',
    'docs\screenshots\main-menu.png',
    'docs\screenshots\info-menu.png',
    'docs\screenshots\floating-menu-button.png',
    'docs\screenshots\settings-mecab.png',
    'docs\screenshots\settings-voicevox.png',
    'docs\screenshots\settings-phrases.png',
    'docs\screenshots\settings-other.png',
    'docs\screenshots\settings-morphology-test.png',
    'docs\screenshots\dictionary-build-log.png',
    'docs\screenshots\version-info.png',
    'work\seed\addWord.csv',
    'work\seed\auto_collection_vocabulary.json',
    'work\seed\merged_from_unidic_csj_lex.csv',
    'work\seed\dicrc',
    'work\seed\char.def',
    'work\seed\unk.def',
    'work\seed\matrix.def',
    'work\seed\rewrite.def',
    'work\seed\feature.def',
    'work\seed\left-id.def',
    'work\seed\right-id.def',
    'work\seed\pos-id.def',
    'work\seed\matrix_adjust.def',
    'work\seed\mecab-ipadic-2.7.0-20070801U8.model',
    'licenses\README.md',
    'licenses\MeCab-BSD.txt',
    'licenses\MeCab-IPADIC-COPYING.txt',
    'licenses\MeCab-IPADIC-NOTICE.md',
    'licenses\NAIST-IPADIC-BSD.txt',
    'licenses\UniDic-CSJ-BSD.txt',
    'licenses\UniDic-CSJ-AUTHORS.txt',
    'licenses\OpenJTalk-Dictionary-BSD.txt',
    'licenses\JMdict-LICENSE.txt',
    'licenses\CMUdict-BSD.txt',
    'licenses\Aozora-Corpus-NOTICE.txt',
    'licenses\BERT-NOTICE.txt',
    'licenses\Qt-NOTICE.txt',
    'licenses\Qt-LGPL-3.0.txt',
    'licenses\ONNX-Runtime-MIT.txt',
    'licenses\ONNX-Runtime-ThirdPartyNotices.txt',
    'licenses\PortAudio-LICENSE.txt',
    'licenses\Boost-Software-License-1.0.txt'
)
foreach ($relativePath in $requiredDataFiles) {
    $requiredPath = Join-Path $sourcePath $relativePath
    if (-not [System.IO.File]::Exists($requiredPath)) {
        throw "Required release data file is missing: $requiredPath"
    }
}

$bertHeads = @(Get-ChildItem -LiteralPath (Join-Path $sourcePath 'dbStatic\bert') -Filter 'head_*.bin' -File)
if ($bertHeads.Count -eq 0) {
    throw "Required BERT reading heads are missing: $(Join-Path $sourcePath 'dbStatic\bert\head_*.bin')"
}

$outputDir = [System.IO.Path]::GetDirectoryName($outputPath)
if (-not [System.IO.Directory]::Exists($outputDir)) {
    [System.IO.Directory]::CreateDirectory($outputDir) | Out-Null
}
if ([System.IO.File]::Exists($outputPath)) {
    throw "Output ZIP already exists: $outputPath"
}

# VOICEVOX Core must be downloaded separately from its official release.
# Never copy these DLLs from a local build directory into a release ZIP.
$excludedNames = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
$excludedNames.Add('voicevox_core.dll') | Out-Null
$excludedNames.Add('voicevox_onnxruntime.dll') | Out-Null
$excludedNames.Add('honsura.csv') | Out-Null
$excludedNames.Add('fantasynames.csv') | Out-Null
$excludedNames.Add('confirm_requests.sqlite') | Out-Null
$excludedNames.Add('nbest_training.sqlite') | Out-Null
$excludedNames.Add('ai_output_dict.csv') | Out-Null
$excludedNames.Add('model_autocorpus') | Out-Null
$excludedNames.Add('qtMecabon2.ini') | Out-Null
$excludedNames.Add('qtMecabon2_new.exe') | Out-Null
$excludedNames.Add('UniDic.csv') | Out-Null

# Do not package build-machine copies of the VC++ runtime.  An older app-local
# runtime takes precedence over the current system redistributable and can make
# voicevox_onnxruntime.dll fail in DllMain (Win32 error 1114 / result 29).
@(
    'concrt140.dll',
    'msvcp140.dll',
    'msvcp140_1.dll',
    'msvcp140_2.dll',
    'msvcp140_atomic_wait.dll',
    'msvcp140_codecvt_ids.dll',
    'vccorlib140.dll',
    'vcruntime140.dll',
    'vcruntime140_1.dll'
) | ForEach-Object { $excludedNames.Add($_) | Out-Null }

$files = [System.Collections.Generic.List[System.IO.FileInfo]]::new()
$originalUniDicRoot = (Join-Path $sourcePath 'unidic-csj-202302_full') + '\'
$downloadedNeologdRoot = (Join-Path $sourcePath 'neologd') + '\'
$vvmRoot = (Join-Path $sourcePath 'vvm') + '\'
$bertRoot = (Join-Path $sourcePath 'dbStatic\bert') + '\'
$sourceChecksumPath = Join-Path $sourcePath 'SHA256SUMS.txt'
$nbestExperimentRoot = (Join-Path $sourcePath 'tools\nbest_training\experiment_20260827') + '\'
foreach ($candidate in (Get-ChildItem -LiteralPath $sourcePath -Recurse -File)) {
    # VVM音声モデルは利用者が必要なものを別途取得する。テスト用のVVMが
    # staging/vvm に置かれていても、公開ZIPには一切含めない。
    $relativePath = $candidate.FullName.Substring($sourcePath.Length).TrimStart('\', '/')
    $normalizedRelativePath = $relativePath.Replace('\', '/')
    if ($excludedNames.Contains($candidate.Name)) { continue }
    # Cost-training outputs may contain locally collected vocabulary/features.
    # Publish only the redistributable IPA base model.
    if ($normalizedRelativePath -match '^work/seed/model(?:$|_autocorpus$|_corpus_large$|_mycorpus$|_checkpoint$|-\d{14}$|.*\.zip$)') { continue }
    if ($normalizedRelativePath -eq 'work/seed/model_stages.ini') { continue }
    if ($candidate.Name -match '^autocorpus') { continue }
    if ($candidate.FullName.StartsWith($vvmRoot, [System.StringComparison]::OrdinalIgnoreCase) -and $candidate.Extension -eq '.vvm') { continue }
    if ($candidate.Extension -eq '.csv' -and $candidate.Name -like '*neologd*') { continue }
    if ($candidate.FullName.StartsWith($originalUniDicRoot, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($candidate.FullName.StartsWith($downloadedNeologdRoot, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($candidate.FullName.StartsWith($bertRoot, [System.StringComparison]::OrdinalIgnoreCase) -and $candidate.Name -like '*.bak*') { continue }
    if ($candidate.Extension -eq '.pyc' -or $candidate.FullName -like '*\__pycache__\*') { continue }
    if ($candidate.FullName.StartsWith($nbestExperimentRoot, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($candidate.FullName.Equals($sourceChecksumPath, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($candidate.FullName -eq $outputPath) { continue }
    $files.Add($candidate)
}

$selectedBytes = ($files | Measure-Object Length -Sum).Sum
Write-Host "Selected release files: $($files.Count), $([math]::Round($selectedBytes / 1MB, 1)) MiB before compression"

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipArchive]$archive = [System.IO.Compression.ZipFile]::Open(
    $outputPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in $files) {
        $relativePath = $file.FullName.Substring($sourcePath.Length).TrimStart('\', '/')
        $entryName = $relativePath.Replace('\', '/')
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $file.FullName, $entryName,
            [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }

    # Generate checksums from the files actually included in this archive.
    # The staging directory may also contain locally installed VoiceVox/VVM
    # files, so a pre-existing checksum list must not be copied verbatim.
    $checksumEntry = $archive.CreateEntry('SHA256SUMS.txt')
    $checksumStream = $checksumEntry.Open()
    $checksumWriter = [System.IO.StreamWriter]::new(
        $checksumStream, [System.Text.UTF8Encoding]::new($false))
    try {
        foreach ($file in ($files | Sort-Object FullName)) {
            $relativePath = $file.FullName.Substring($sourcePath.Length).TrimStart('\', '/')
            $entryName = $relativePath.Replace('\', '/')
            $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            $checksumWriter.WriteLine("$hash  $entryName")
        }
    }
    finally {
        $checksumWriter.Dispose()
        $checksumStream.Dispose()
    }
}
finally {
    $archive.Dispose()
}

Write-Host "Release ZIP created: $outputPath"
Write-Host "Version: $releaseVersion"
Write-Host 'Included: static databases, sample analysis/NBestDB tools, and licence notices'
Write-Host "Included: BERT encoder, vocabulary, and $($bertHeads.Count) reading heads"
Write-Host 'Included: vvm/ placement directory and guide (voice models are not included)'
Write-Host 'Excluded: intermediate/checkpoint/history cost models, qtMecabon2.ini, confirm_requests.sqlite, nbest_training.sqlite, obsolete UniDic.csv alias, downloaded UniDic/NEologd sources, NEologd seed CSVs, honsura.csv, FantasyNames.csv, VVM models, VoiceVox DLLs, and app-local Visual C++ runtime DLLs'
