#include "appversion.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>

// 정적 멤버 초기값
bool AppVersion::s_loaded = false;
QString AppVersion::s_title;
QString AppVersion::s_filePath;

// 파일을 못 찾았을 때 쓰는 기본 제목
static const char *kDefaultTitle = "AutoDraft";

// 찾을 파일 이름
static const char *kVersionFileName = "version.txt";

// exe 폴더에서 몇 단계 위까지 찾을지
static const int kMaxParentLevels = 3;

QString AppVersion::titleText()
{
    if (!s_loaded)
        load();
    return s_title;
}

QString AppVersion::filePath()
{
    if (!s_loaded)
        load();
    return s_filePath;
}

void AppVersion::load()
{
    s_loaded = true;
    s_title = QString::fromLatin1(kDefaultTitle);
    s_filePath.clear();

    // 1) exe 폴더에서 시작해 위로 올라가며 version.txt 를 찾는다.
    QDir dir(QCoreApplication::applicationDirPath());
    for (int level = 0; level <= kMaxParentLevels; ++level) {
        const QString candidate = dir.absoluteFilePath(QString::fromLatin1(kVersionFileName));
        if (QFileInfo::exists(candidate)) {
            s_filePath = candidate;
            break;
        }
        // 더 올라갈 폴더가 없으면(드라이브 루트) 중단
        if (!dir.cdUp())
            break;
    }

    if (s_filePath.isEmpty())
        return; // 파일 없음 → 기본값 유지

    // 2) 파일을 열어 비어 있지 않은 첫 줄을 제목으로 쓴다.
    QFile file(s_filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return; // 열기 실패 → 기본값 유지

    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8); // 한글이 들어가도 깨지지 않게 UTF-8 로 읽음
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (!line.isEmpty()) {
            s_title = line;
            break;
        }
    }
}
