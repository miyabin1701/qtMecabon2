#pragma once

// voicevox-core APIバージョン切り替えスイッチ
// 1 = 旧バージョン(現行, voicevox_core.dll 旧API)を使用
// 0 = 0.16.4専用API (voicevox_core.dll 新API・onnxruntime分離ロード)を使用
//
// 切り替え対象:
//   voicevox_core.h / VoiceVoxCoreWrapper.h・.cpp / VoiceVoxTtsEngine.h /
//   VoicevoxTtsEngine.cpp / AccentCorrectionDialog.cpp
#define OLDVOICEVOXversionNo 0

// AudioQuery JSONのトップレベルscale系フィールド（speed/pitch/volume）の
// キー命名規則切り替え。
// 0 = 0.16.4 API: camelCase（speedScale/pitchScale/volumeScale）
//     0.17系は関数引数が追加・変更されており、この実装とは非互換。
// 1 = 旧バージョン(0.14系以前?): snake_case（speed_scale/pitch_scale/volume_scale）
// ※voicevox_core側のバージョンアップでキー名がsnake_case→camelCaseへ変更されて
//   いたが、VoicevoxTtsEngine.cpp移植時にここだけ追随できておらず、速度/ピッチ/
//   音量の設定値が実際には一切VoiceVoxへ反映されていなかった不具合の真因
//   （accent_phrases配下のpause_mora.vowel_length＝「無音」設定は元々snake_case
//   のままで正しかったため、そこだけは効いていた）。
//   古いvoicevox_core.dllに戻すことがあった場合に備え、旧キー名のコードを
//   #if 0相当で残しておく。
#define VOICEVOX14 0
