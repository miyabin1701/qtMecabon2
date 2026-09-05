/**
 * @file pdf2txt.cpp
 * @brief 小説家になろうサイトの縦書きpdfファイルをtxtファイルに変換する
 * @author m.kawakami
 * @date 21/05/??
 */

//#include <afxwin.h>
//#include "stdafx.h"
#include "PdfRdTxt.h"
#include <mlang.h>
#include <stdio.h>
#include <io.h>
#include <wchar.h>
#include <fcntl.h>
#include "cmultilang.h"


#pragma comment(lib, "comctl32.lib")
//#pragma comment(lib, "Mlang.lib")
PdfReadText	PdfRead;


static int nCodePage = 0;


#if 0
/**
 * @fn
 * 指定コードページの文字列をユニコードに変換
 * @brief 指定コードページの文字列をユニコードに変換
 * @param (codepage) 元のコードページ
 * @param (*pszCPstr) 元のコードページの文字列
 * @param (*pszUni) ユニコードの文字列をストアするバッファ
 * @param (lenUni) ユニコードの文字列をストアするバッファの長さ(byte)
 * @return -1:エラー　0以上:ユニコードサイズ
 * @sa
 * @detail 指定コードページの文字列をユニコードに変換
 */
int CodePageToUni( UINT codepage, char *pszCPstr, int lenCPstr, char *pszUni, int lenUni )
{	IMultiLanguage2 *pIML2;		// IMultiLanguage オブジェクトを作成	暫定　毎度クリエイトするのは無駄 
	
	CoInitialize( NULL );
//	HRESULT hr = CoCreateInstance( CLSID_CMultiLanguage, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &pIML2 ));
	HRESULT hr = CoCreateInstance( CLSID_CMultiLanguage, NULL, CLSCTX_INPROC_SERVER, IID_IMultiLanguage2, ( void ** )( &pIML2 ));
	if ( !SUCCEEDED( hr ))
	{	CoUninitialize();
		return ( -1 );
	}
	UINT pcSrcSize = lenCPstr;	//( lstrlen(( LPCTSTR )pszCPstr ) + 1 ) * sizeof( TCHAR );		// バイト数で格納するバッファへのポインタ
	UINT pcDestSize = lenUni;														// 文字列のバイト数
																					// コードページから Unicode 文字列に変換
	pIML2->ConvertStringToUnicode( 0, codepage, ( CHAR * )pszCPstr, &pcSrcSize, ( WCHAR * )pszUni, &pcDestSize );
	pIML2->Release();
	CoUninitialize();
	*((( WCHAR * )pszUni ) + pcDestSize ) = L'\0';
	return (( pcDestSize <= 0 )? 0: pcDestSize );
}
#endif


/**
 * @fn
 * コードページの初期化
 * @brief コードページの初期化
 * @return なし
 * @sa
 * @detail コードページの初期化
 */
void initializeCodePage()
{	nCodePage = 0;
}


/**
 * @fn
 * カレントコードページの取得
 * @brief カレントコードページの取得
 * @return なし
 * @sa
 * @detail カレントコードページの取得
 */
#define currentCodePage()	analizCodePage( NULL, 0 )


/**
 * @fn
 * コードページの解析
 * @brief コードページの解析
 * @param (*pBuf) ソース文字列
 * @param (cbBuf) ソース文字列長さ
 * @return コードページ
 * @sa
 * @detail コードページの解析
 */
int analizCodePage( char *pBuf, int cbBuf )
{   CMultiLang cml;

	if (( nCodePage == 0 ) &&		// ( seekPos == 0 )	// 初回の読み込み？ 
				( pBuf != NULL ))
    {
        nCodePage = cml.analizCodePage( pBuf, cbBuf );
#if 0
        CoInitialize( NULL );	// 文字コード判定
		IMultiLanguage2 *pIMulLang;
		if ( CoCreateInstance( CLSID_CMultiLanguage, NULL, CLSCTX_INPROC_SERVER,
			IID_IMultiLanguage2, ( void** )&pIMulLang ) == S_OK )
		{	int					detectEncCount = 1, cbBufcpy = cbBuf;
			DetectEncodingInfo	detectEnc;

			// DetectInputCodepage関数の場合
			//   byte *data    - 調べたいデータ
			//   int   dataLen - 調べたいデータのバイト数を渡し、
			//                   処理されたバイト数を受け取る
			if ( pIMulLang->DetectInputCodepage(
				MLDETECTCP_NONE, 0, pBuf, &cbBufcpy,
					&detectEnc, &detectEncCount ) == S_OK )
			{	nCodePage = detectEnc.nCodePage;
				// コードページが UNICODE 以外の場合 ANSI に変更		
				if ( nCodePage == 20127 )	// コードページが 20127(US-ASCII) の場合 UTF-8 に変更
				{	nCodePage = 65001;
				}
				else if (( nCodePage != 1200 ) &&	// UTF-16LE
						( nCodePage != 1201 ) &&	// UTF-16BE
						( nCodePage != 65001 ))		// UTF-8
				{	nCodePage = 932;				// 日本語シフトJIS
			}	}
			pIMulLang->Release();
		}
		CoUninitialize();
#endif
    }
	return ( nCodePage );
}


#if 0
wchar_t *exchgExt( wchar_t *szFile, wchar_t *szNewExt )
{	wchar_t drive[_MAX_DRIVE];
	wchar_t dir[_MAX_DIR * 2];
	wchar_t fname[_MAX_FNAME];
	wchar_t ext[_MAX_EXT];
	wchar_t path[_MAX_PATH * 2];

	_wsplitpath( szFile, drive, dir, fname, ext );
	_wmakepath( path, drive, dir, fname, szNewExt );
	return ( _wcsdup( path ));
}
#endif


/**
 * @fn
 * コードページの解析
 * @brief コードページの解析
 * @param (*szFile) ソース.pdfファイル
 * @param (*szOutFile) 変換後書き込むテキストファイル名
 * @return なし
 * @sa
 * @detail 小説家になろうサイトの縦書き.pdfファイルからテキストを抽出し出力ファイルへ書き出す
 */
// 行末が文の区切り（句読点・括弧閉じ等）かどうか判定（UTF-8）
static int isLineEndingSentence( const char* line )
{
    int len = (int)strlen( line );
    while ( len > 0 && ( line[len-1] == '\r' || line[len-1] == '\n' )) --len;
    if ( len < 3 ) return 0;
    const unsigned char* p = (const unsigned char*)line + len - 3;
    // 。E3 80 82  、E3 80 81  」E3 80 8D  』E3 80 8F  〕E3 80 95  ）EF BC 89
    if ( p[0] == 0xE3 && p[1] == 0x80 &&
        ( p[2] == 0x82 || p[2] == 0x81 || p[2] == 0x8D || p[2] == 0x8F || p[2] == 0x95 )) return 1;
    // ！EF BC 81  ？EF BC 9F  ）EF BC 89
    if ( p[0] == 0xEF && p[1] == 0xBC &&
        ( p[2] == 0x81 || p[2] == 0x9F || p[2] == 0x89 )) return 1;
    // …E2 80 A6
    if ( p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0xA6 ) return 1;
    return 0;
}

// 行頭が記号付き箇条書きかどうか判定（UTF-8）
static int isLineStartingWithBullet( const char* line )
{
    const unsigned char* p = (const unsigned char*)line;
    if ( p[0] == 0xE3 && p[1] == 0x83 && p[2] == 0xBB ) return 1;  // ・U+30FB
    if ( p[0] == 0xE2 && p[1] == 0x97 && p[2] == 0x8F ) return 1;  // ●U+25CF
    if ( p[0] == 0xE2 && p[1] == 0x97 && p[2] == 0x8B ) return 1;  // ○U+25CB
    if ( p[0] == 0xE2 && p[1] == 0x96 && p[2] == 0xA0 ) return 1;  // ■U+25A0
    if ( p[0] == 0xE2 && p[1] == 0x96 && p[2] == 0xA1 ) return 1;  // □U+25A1
    if ( p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0xBB ) return 1;  // ※U+203B
    if ( p[0] == 0xE2 && p[1] == 0x96 && p[2] == 0xB6 ) return 1;  // ▶U+25B6
    // ①-⑨ U+2460-U+2468 = E2 91 A0-A8
    if ( p[0] == 0xE2 && p[1] == 0x91 && p[2] >= 0xA0 && p[2] <= 0xA8 ) return 1;
    return 0;
}

// 行頭が半角/全角URLで始まるかどうか判定（UTF-8）
// 折り返しで複数行に渡るURLは、空行に達するまで呼び出し側で抑制継続する
static int isLineStartingWithUrl( const char* line )
{
    if ( strncmp( line, "http://", 7 ) == 0 )  return 1;
    if ( strncmp( line, "https://", 8 ) == 0 ) return 1;
    if ( strncmp( line, "ｈｔｔｐ：／／", strlen( "ｈｔｔｐ：／／" )) == 0 )  return 1;
    if ( strncmp( line, "ｈｔｔｐｓ：／／", strlen( "ｈｔｔｐｓ：／／" )) == 0 ) return 1;
    return 0;
}

// ヒナプロジェクト形式（なろう縦書きPDF）かどうか判定
// page0のUTF-8テキストに「ヒナプロジェクト」が含まれていれば true
static bool isHinaProjPdf( const char* utf8Page0 )
{
    // UTF-8: ヒ=E3 83 92  ナ=E3 83 8A  プ=E3 83 97  ロ=E3 83 AD  ジ=E3 82 B8  ェ=E3 82 A7  ク=E3 82 AF  ト=E3 83 88
    if ( strstr( utf8Page0, "\xE3\x83\x92\xE3\x83\x8A\xE3\x83\x97\xE3\x83\xAD\xE3\x82\xB8\xE3\x82\xA7\xE3\x82\xAF\xE3\x83\x88" ) != NULL )
        return true;
    // 英語表記 "HinaProject" にも対応
    if ( strstr( utf8Page0, "HinaProject" ) != NULL )
        return true;
    return false;
}

// なろう縦書きPDF変換（ヒナプロジェクト形式専用）
// 戻り値: true=変換成功, false=ヒナプロ形式でないため未変換
bool Pdf2Txt( wchar_t *szFile, wchar_t *szOutFile )
{	DWORD page, pageLen;
    CMultiLang cml;
	FILE *fp;
	unsigned char ReadBuf[MAXPAGELENGTH];
	int prevWasBlank = 0;	// 連続空行抑制フラグ
	int suppressingUrl = 0;	// URL行（折り返し含む）抑制フラグ
	bool isHinaProj = false;

	initializeCodePage();	//	nCodePage = 0;
    if (( fp = _wfopen( szOutFile, L"wt" )) == NULL )
	{	return false;
	}
	PdfRead.PdfOpen( szFile );
	for ( page = 0; page < PdfRead.PageCnt; page++ )
	{	pageLen = PdfRead.PdfReadPage( page, ( char * )ReadBuf, sizeof( ReadBuf ));
		if ( page == 0 )
		{	analizCodePage(( char * )ReadBuf, pageLen );
            // page0でヒナプロジェクト判定
            if (( ReadBuf[0] | ReadBuf[1]) != 0 )
            {   char Utf8Page0[MAXPAGELENGTH];
                cml.UniToUTF8(( char * )ReadBuf, Utf8Page0, ( int )sizeof( Utf8Page0 ));
                if ( !isHinaProjPdf( Utf8Page0 ))
                {   // ヒナプロ形式でない: 出力ファイルを閉じて削除し false を返す
                    PdfRead.PdfClose();
                    fclose( fp );
                    _wremove( szOutFile );
                    return false;
                }
                isHinaProj = true;
            }
        }
        if (( ReadBuf[0] | ReadBuf[1]) != 0 )	// 23/09/03 ユニコード(utf16)なので2バイト単位
        {
            char Utf8Buf[MAXPAGELENGTH];
			char *line, *next, *p;

            cml.UniToUTF8(( char * )ReadBuf, ( char * )Utf8Buf,  ( int )sizeof( Utf8Buf ));
			// 行単位で走査（連続空行のみ1行に圧縮、その他はそのまま出力）
			for ( line = Utf8Buf; line != NULL; line = next )
			{	next = strchr( line, '\n' );
				if ( next != NULL ) *next++ = '\0';
				// 末尾\r除去
				int len = (int)strlen( line );
				if ( len > 0 && line[len-1] == '\r' ) line[--len] = '\0';
				// 空白のみの行かチェック
				for ( p = line; *p == ' ' || *p == '\t'; p++ ) { ; }
				if ( *p == '\0' )
				{	// 空行: 連続空行を1行に圧縮、URL抑制もここで解除
					suppressingUrl = 0;
					if ( !prevWasBlank )
					{	fprintf( fp, "\n" );
						prevWasBlank = 1;
					}
				}
				else if ( !suppressingUrl && isLineStartingWithUrl( p ))
				{	// URL行: 折り返し分も含め次の空行まで出力しない（読み上げ対象から除外）
					suppressingUrl = 1;
					prevWasBlank = 0;
				}
				else if ( suppressingUrl )
				{	// URL行の続き（折り返し分）: 出力しない
					prevWasBlank = 0;
				}
				else if ( isLineStartingWithBullet( p ))
				{	// 箇条書き: 読み上げポーズ用「、」付けて出力
					fprintf( fp, "%s、\n", p );
					prevWasBlank = 0;
				}
				else
				{	// 通常行: そのまま出力
					fprintf( fp, "%s\n", p );
					prevWasBlank = 0;
				}
			}
	}	}
	PdfRead.PdfClose();
	fclose( fp );
	return true;
}


// 一般PDF変換（未実装）
// 戻り値: true=変換成功, false=未対応/失敗
bool Pdf2TxtGeneral( wchar_t* /*szFile*/, wchar_t* /*szOutFile*/ )
{
    return false;  // TODO: 実装
}

