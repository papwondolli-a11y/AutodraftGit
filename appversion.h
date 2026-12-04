#ifndef APPVERSION_H
#define APPVERSION_H

#include <QString>

// ============================================================================
//  AppVersion
//  - 프로그램 제목/버전 문자열(예: "AutoDraft v1.2(26.12.04)")을
//    소스에 박아 두지 않고 외부 파일 version.txt 에서 읽어 온다.
//  - 버전만 바꿀 때 다시 빌드하지 않고 version.txt 만 고치면 된다.
//
//  찾는 위치 (먼저 찾은 것 사용):
//    1) exe 가 있는 폴더의 version.txt
//    2) 그 위 폴더들 (최대 3단계 위까지)
//       - 개발 빌드: build\...\debug\AutoDraft.exe → 프로젝트 폴더의 version.txt
//       - 실행 폴더: AutoDraft\AutoDraft.exe      → 프로젝트 폴더의 version.txt
//
//  파일 형식: UTF-8 텍스트. 비어 있지 않은 첫 줄이 제목 문자열이 된다.
//  파일이 없거나 비어 있으면 기본값 "AutoDraft" 를 돌려준다.
// ============================================================================
class AppVersion
{
public:
    // 제목 문자열 (예: "AutoDraft v1.2(26.12.04)")
    // 처음 한 번만 파일을 읽고 이후에는 저장해 둔 값을 돌려준다.
    static QString titleText();

    // 실제로 읽은 version.txt 의 전체 경로 (못 찾았으면 빈 문자열)
    static QString filePath();

private:
    // version.txt 를 찾아 읽어서 s_title / s_filePath 를 채운다.
    static void load();

    static bool s_loaded;      // 이미 읽었는지 여부
    static QString s_title;    // 읽어 온 제목 문자열
    static QString s_filePath; // 읽은 파일 경로
};

#endif // APPVERSION_H
