#ifndef VOICEVOX_CORE_INCLUDE_GUARD
#define VOICEVOX_CORE_INCLUDE_GUARD

// voicevox_core.h ディスパッチャ
// OLDVOICEVOXversionNo (VoiceVoxApiSwitch.h) の値で新旧どちらのAPIヘッダを使うか切り替える。
#include "VoiceVoxApiSwitch.h"

#if OLDVOICEVOXversionNo
#include "voicevox_core_old.h"
#else
#include "voicevox_core_new.h"
#endif

#endif // VOICEVOX_CORE_INCLUDE_GUARD
