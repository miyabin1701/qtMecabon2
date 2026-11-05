cmake_minimum_required(VERSION 3.5)

project(qtMecabon2 VERSION 2.0.1 LANGUAGES CXX)

find_package(Git QUIET)
set(QTMECABON_GIT_REVISION "unknown")
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
        OUTPUT_VARIABLE QTMECABON_GIT_REVISION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/AppVersion.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/AppVersion.h"
    @ONLY)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Sql LinguistTools Concurrent Multimedia Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Sql LinguistTools Concurrent Multimedia Network)

# Boostの場所は開発機固有の絶対パスへ固定しない。
# BOOST_ROOT/CMAKE_PREFIX_PATH、またはBoost_DIRで利用者が指定する。
# 未指定の場合は、ソースツリーの親側3階層までにあるboost_*も探す。
# 例: <workspace>/qt/qtMecabon2/qtMecabon2 と <workspace>/boost_1_88_0。
# ドライブ名やユーザー固有パスには依存しない。
if(NOT Boost_DIR AND NOT BOOST_ROOT AND NOT DEFINED ENV{BOOST_ROOT})
    file(GLOB _qtmecabon_boost_roots LIST_DIRECTORIES true
        "${CMAKE_CURRENT_SOURCE_DIR}/../boost_*"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../boost_*"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../boost_*")
    list(SORT _qtmecabon_boost_roots)
    list(REVERSE _qtmecabon_boost_roots)
    foreach(_boost_root IN LISTS _qtmecabon_boost_roots)
        if(NOT EXISTS "${_boost_root}/boost/version.hpp")
            continue()
        endif()
        set(BOOST_ROOT "${_boost_root}" CACHE PATH "Auto-detected Boost root")
        if(EXISTS "${_boost_root}/stage/lib")
            set(BOOST_LIBRARYDIR "${_boost_root}/stage/lib" CACHE PATH "Auto-detected Boost library directory")
        endif()
        file(GLOB _qtmecabon_boost_configs LIST_DIRECTORIES true
            "${_boost_root}/stage/lib/cmake/Boost-*"
            "${_boost_root}/lib/cmake/Boost-*")
        list(SORT _qtmecabon_boost_configs)
        list(REVERSE _qtmecabon_boost_configs)
        if(_qtmecabon_boost_configs)
            list(GET _qtmecabon_boost_configs 0 _boost_config_dir)
            set(Boost_DIR "${_boost_config_dir}" CACHE PATH "Auto-detected Boost CMake package")
        endif()
        message(STATUS "Auto-detected Boost: ${_boost_root}")
        break()
    endforeach()
endif()

# A prebuilt Boost tree may have been produced by a newer compatible MSVC
# toolset (for example vc143 libraries used from a vc142 Qt build).  When the
# user did not choose Boost_COMPILER explicitly, infer the only available tag.
if(MSVC AND NOT Boost_COMPILER AND BOOST_LIBRARYDIR)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_qtmecabon_boost_arch "x64")
    else()
        set(_qtmecabon_boost_arch "x32")
    endif()
    file(GLOB _qtmecabon_boost_variant_libs
        "${BOOST_LIBRARYDIR}/boost_filesystem-vc*-mt-${_qtmecabon_boost_arch}-*.lib")
    set(_qtmecabon_boost_compilers "")
    foreach(_boost_variant IN LISTS _qtmecabon_boost_variant_libs)
        get_filename_component(_boost_variant_name "${_boost_variant}" NAME)
        if(_boost_variant_name MATCHES "boost_filesystem-(vc[0-9]+)-")
            list(APPEND _qtmecabon_boost_compilers "-${CMAKE_MATCH_1}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _qtmecabon_boost_compilers)
    list(LENGTH _qtmecabon_boost_compilers _qtmecabon_boost_compiler_count)
    if(_qtmecabon_boost_compiler_count EQUAL 1)
        list(GET _qtmecabon_boost_compilers 0 _boost_compiler)
        set(Boost_COMPILER "${_boost_compiler}" CACHE STRING "Auto-detected Boost compiler tag")
        message(STATUS "Auto-detected Boost compiler tag: ${Boost_COMPILER}")
    endif()
endif()

# 公式Boost配布物のCMake packageを優先し、見つからない場合は
# CMake標準のFindBoostへフォールバックする。
set(Boost_USE_STATIC_LIBS ON CACHE BOOL "Link Boost static libraries")
find_package(Boost 1.70 QUIET CONFIG COMPONENTS filesystem locale)
if(NOT TARGET Boost::filesystem OR NOT TARGET Boost::locale)
    find_package(Boost 1.70 REQUIRED COMPONENTS filesystem locale)
endif()
remove_definitions(-DQT_NO_DEBUG_OUTPUT)

set(TS_FILES qtMecabon2_ja_JP.ts)

set(PROJECT_SOURCES
        main.cpp
        mainwindow.cpp
        mainwindow.h
        ${TS_FILES}
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
qt_add_executable(qtMecabon2
    MANUAL_FINALIZATION
    ${PROJECT_SOURCES}
    main.cpp
    mainwindow.cpp mainwindow.h
    textcanvas.cpp textcanvas.h
    WindowedTextEditor.cpp WindowedTextEditor.h
    lineoffsetindex.cpp lineoffsetindex.h
    findreplacedialog.cpp findreplacedialog.h
    decodefileautoencoding.cpp decodefileautoencoding.h
    TextEditorStrings.cpp TextEditorStrings.h
    InputTextEntry.h
    KanaSpeechUnit.h
    PlaybackEntry.h
    TtsEntry.h
    AiAnalysisRequest.h
    SharedQueue.h
    playbackthread.h playbackthread.cpp
    analysisthread.h analysisthread.cpp
    portaudiodll.h portaudioif.cpp portaudioif.h
    profilemanager.h profilemanager.cpp settingValuesQt.h
    settingsdialog.h settingsdialog.cpp
    Globals.h Globals.cpp mecab.h
    KanaConverter.h KanaConverter.cpp
    MecabDllWrapper.h MecabDllWrapper.cpp
    LongTokenNBest.h LongTokenNBest.cpp
    PreVoiceVoxAnalysisThread.h PreVoiceVoxAnalysisThread.cpp
    PreVoiceVoxEntry.h
    MecabEntry.h
    FastTextEntry.h
    VoiceEntry.h
    TtsSynthesisThread.h TtsSynthesisThread.cpp
    MisreadContextRule.h MisreadContextRule.cpp
    VoiceVoxTtsEngine.h VoiceVoxTtsEngine.cpp
    AbstractTtsEngine.h
    SapiTtsEngine.h SapiTtsEngine.cpp
    AiAnalysisEntry.h AiAnalysisEntry.cpp
    fasttextthread.h fasttextthread.cpp
	InfoWindow.h InfoWindow.cpp
	AccentAdjustDialog.h AccentAdjustDialog.cpp
	ClickSafeDial.h PlayState.h
	MecabParserThread.h MecabParserThread.cpp
	VoiceVoxCoreWrapper.h VoiceVoxCoreWrapper.cpp
	DictWindow.h DictWindow.cpp
#	llamawrapper.h llamawrapper.cpp llama.h
	winpretranslatemessage.h winpretranslatemessage.cpp
	BuildLogEdit.h BuildLogEdit.cpp
	buildsysdicthread.h buildsysdicthread.cpp
	voicevox_core.h voicevox_core_old.h voicevox_core_new.h VoiceVoxApiSwitch.h IRubyProvider.h
	MecabUniDicWrapper.h MecabUniDicWrapper.cpp
	UnidicRubyProvider.h UnidicRubyProvider.cpp
	ConfirmRequestDb.h ConfirmRequestDb.cpp
	VocabularyDb.h VocabularyDb.cpp
	ContextReadingDb.h ContextReadingDb.cpp
	SharedCorrectionDb.h SharedCorrectionDb.cpp
	ForceConfirmManager.h ForceConfirmManager.cpp
	JMdictDb.h JMdictDb.cpp
	AozoraCorpusDb.h AozoraCorpusDb.cpp
	FlowLayout.h FlowLayout.cpp
	DbLookupEntry.h
	DbResultMap.h
	DbLookupThread.h DbLookupThread.cpp
	BertHomographPredictor.h
	encoder_infer.h
	head_loader.h
	wordpiece_tokenizer.h
	multi_vocab_predictor.h
	ClaudeReadingClient.h ClaudeReadingClient.cpp
	ApiCostTracker.h ApiCostTracker.cpp
	TeikeibunWindow.h TeikeibunWindow.cpp
	PdfRdTxt.h pdfRdTxt.cpp
	RdPdfTkn.h RdPdfTkn.cpp
	WebNovelFetchDialog.h WebNovelFetchDialog.cpp
	pdf2txt.cpp
	miniz.c
	cmultilang.h cmultilang.cpp
    )
# Define target properties for Android with Qt 6 as:
#    set_property(TARGET qtMecabon2 APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
#                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
# For more information, see https://doc.qt.io/qt-6/qt-add-executable.html#target-creation

    qt_create_translation(QM_FILES ${CMAKE_SOURCE_DIR} ${TS_FILES})
else()
    if(ANDROID)
        add_library(qtMecabon2 SHARED
            ${PROJECT_SOURCES}
        )
# Define properties for Android with Qt 5 after find_package() calls as:
#    set(ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    else()
        add_executable(qtMecabon2
            ${PROJECT_SOURCES}
        )
    endif()

    qt5_create_translation(QM_FILES ${CMAKE_SOURCE_DIR} ${TS_FILES})
endif()

target_include_directories(qtMecabon2 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/onnxruntime_include
)

# 共有補正DBの生成・監査をGUIから独立して回帰試験するための保守ツール。
# 通常配布物には含めず、必要なときだけ明示的にビルドする。
add_executable(shared_correction_db_tool EXCLUDE_FROM_ALL
    SharedCorrectionDbTool.cpp
    SharedCorrectionDb.cpp
    SharedCorrectionDb.h
)
target_link_libraries(shared_correction_db_tool PRIVATE
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Sql
)

# --- MeCab本体(libmecab.dll)をqtMecabon2のビルドと合わせて自動ビルドする ---
# mecab_src/はqtMecabon2リポジトリ直下（qtMecabon2/の一つ上）に配置されたMeCab 0.996のソース一式。
# 変更がなければMSBuildの増分ビルドでほぼ即時終了するため、毎回の通常ビルドへの負荷は小さい。
if (WIN32)
    set(MECAB_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../mecab_src")
    set(MECAB_BUILT_DLL "${MECAB_SRC_DIR}/MeCab/x64/Release/libmecab.dll")

    if (EXISTS "${MECAB_SRC_DIR}/build_libmecab.bat")
        add_custom_target(build_libmecab
            COMMAND "${MECAB_SRC_DIR}/build_libmecab.bat"
            WORKING_DIRECTORY "${MECAB_SRC_DIR}"
            COMMENT "Building libmecab.dll (x64 Release) from mecab_src"
            VERBATIM
        )
        add_dependencies(qtMecabon2 build_libmecab)

        add_custom_command(TARGET qtMecabon2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MECAB_BUILT_DLL}"
                "$<TARGET_FILE_DIR:qtMecabon2>/libmecab64.dll"
            COMMENT "Copying libmecab.dll -> libmecab64.dll next to qtMecabon2.exe"
        )
    endif()

    # --- MeCab関連ツール(mecab.exe/mecab-dict-index/mecab-cost-train/mecab-dict-gen)も合わせて自動ビルドする ---
    # mecab_src/DictTools/はcsv辞書の1行コメント(#)対応が必要な辞書コンパイルツール群のソース(x64 Release)。
    # ビルド後、qtMecabon2.exeと同じフォルダに配置する(mecabPathのデフォルト値もこれに合わせてbaseDir/mecab.exeとしている)。
    set(DICTTOOLS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../mecab_src/DictTools")
    set(DICTTOOLS_OUT_DIR "${DICTTOOLS_SRC_DIR}/x64/Release")

    if (EXISTS "${DICTTOOLS_SRC_DIR}/build_dicttools.bat")
        add_custom_target(build_dicttools
            COMMAND "${DICTTOOLS_SRC_DIR}/build_dicttools.bat"
            WORKING_DIRECTORY "${DICTTOOLS_SRC_DIR}"
            COMMENT "Building mecab/mecab-dict-index/mecab-cost-train/mecab-dict-gen (x64 Release) from mecab_src/DictTools"
            VERBATIM
        )
        add_dependencies(qtMecabon2 build_dicttools)

        add_custom_command(TARGET qtMecabon2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DICTTOOLS_OUT_DIR}/mecab.exe"
                "$<TARGET_FILE_DIR:qtMecabon2>/mecab.exe"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DICTTOOLS_OUT_DIR}/mecab-dict-index.exe"
                "$<TARGET_FILE_DIR:qtMecabon2>/mecab-dict-index.exe"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DICTTOOLS_OUT_DIR}/mecab-cost-train.exe"
                "$<TARGET_FILE_DIR:qtMecabon2>/mecab-cost-train.exe"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DICTTOOLS_OUT_DIR}/mecab-dict-gen.exe"
                "$<TARGET_FILE_DIR:qtMecabon2>/mecab-dict-gen.exe"
            COMMENT "Copying MeCab tools -> next to qtMecabon2.exe"
        )
    endif()
endif()

if(MSVC)
    target_compile_options(qtMecabon2 PRIVATE /utf-8 $<$<CONFIG:Release>:/Zi>)
    target_link_options(qtMecabon2 PRIVATE $<$<CONFIG:Release>:/DEBUG>)
endif()

target_link_libraries(qtMecabon2 PRIVATE Qt${QT_VERSION_MAJOR}::Widgets
	Qt${QT_VERSION_MAJOR}::Concurrent
	Qt${QT_VERSION_MAJOR}::Multimedia
	Qt${QT_VERSION_MAJOR}::Sql
	Qt${QT_VERSION_MAJOR}::Network
    Boost::filesystem
    Boost::locale
    ole32
    oleaut32
    uuid
    version
    winmm
	${CMAKE_CURRENT_SOURCE_DIR}/portaudio_x64.lib
	${CMAKE_CURRENT_SOURCE_DIR}/onnxruntime.lib
    PRIVATE)

target_include_directories(qtMecabon2 PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated")

# --- BERT同形異音語判定用ONNX Runtime(qtMecabon2-yomikataで検証済みv1.13.1、
#     VoiceVox同梱のvoicevox_onnxruntime.dllとは別物、独立したOrt::Env/Sessionを使う) ---
if (WIN32)
    add_custom_command(TARGET qtMecabon2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/onnxruntime.dll"
            "$<TARGET_FILE_DIR:qtMecabon2>/onnxruntime.dll"
        COMMENT "Copying onnxruntime.dll (BERT用) -> next to qtMecabon2.exe"
    )
endif()

# 辞書・コーパス由来データのライセンス・出典文書。
# Release ZIPの元になる実行フォルダーへ一式を常にコピーする。
set(THIRD_PARTY_LICENSE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../licenses")
add_custom_command(TARGET qtMecabon2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:qtMecabon2>/licenses"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${THIRD_PARTY_LICENSE_DIR}"
        "$<TARGET_FILE_DIR:qtMecabon2>/licenses"
    COMMENT "Copying dictionary and corpus licence notices -> licenses"
)
#	${CMAKE_CURRENT_SOURCE_DIR}/llama-cpph/llama.lib)

target_compile_definitions(qtMecabon2 PRIVATE UNICODE _UNICODE)

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
if(${QT_VERSION} VERSION_LESS 6.1.0)
  set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.qtMecabon2)
endif()
set_target_properties(qtMecabon2 PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS qtMecabon2
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY "${THIRD_PARTY_LICENSE_DIR}/" DESTINATION "licenses")

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(qtMecabon2)
endif()

if (WIN32)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/qtMecabon2.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/qtMecabon2.rc"
        @ONLY)
    set(APP_ICON_RESOURCE_WINDOWS "${CMAKE_CURRENT_BINARY_DIR}/qtMecabon2.rc")
    target_sources(qtMecabon2 PRIVATE ${APP_ICON_RESOURCE_WINDOWS})
endif()

qt_add_resources(qtMecabon2 "resources"
    PREFIX "/"
    FILES
        resources/qtmecabon_icon_32x32.png
)
