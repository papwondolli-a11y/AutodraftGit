# 배치 파일(.bat) 안내

`C:\autodraftGit` 안의 `.bat` 파일 7개를 정리한 문서입니다.
모두 **Qt 6 + MinGW(qmake)** 로 AutoDraft 를 설치·빌드·실행·배포하기 위한 스크립트입니다.

## 한눈에 보기

| 파일 | 직접 실행? | 하는 일 |
|---|---|---|
| [`setup.bat`](setup.bat) | O (처음 한 번) | Qt·MinGW 컴파일러가 없으면 내려받아 설치 |
| [`build.bat`](build.bat) | O | 릴리스 빌드 → `AutoDraft\` 실행 폴더 만들기 → 바로가기 생성 |
| `build.bat debug` | O | 디버그 빌드만 (`build\debug\AutoDraftGit.exe`) |
| [`run.bat`](run.bat) | O | `AutoDraft\AutoDraft.exe` 실행 |
| [`scripts\make_release.bat`](scripts/make_release.bat) | O (배포할 때) | 누구나 받아 쓸 수 있는 배포용 ZIP 만들기 |
| [`translations\build_translations.bat`](translations/build_translations.bat) | O (UI 문구 바뀔 때) | 영문 번역 파일(.ts/.qm) 갱신 |
| [`scripts\env.bat`](scripts/env.bat) | X (다른 bat 이 호출) | Qt·MinGW 위치를 찾아 PATH 에 추가 |
| [`scripts\deploy.bat`](scripts/deploy.bat) | X (build/make_release 가 호출) | 실행 폴더에 exe·Qt DLL·리소스 복사 |

## 일반적인 사용 순서

```
setup.bat          (처음 한 번: 개발 도구 설치)
   ↓
build.bat          (코드 바꿀 때마다: 빌드 + AutoDraft\ 폴더 갱신)
   ↓
run.bat            (실행. 또는 AutoDraft 바로가기 / AutoDraft\AutoDraft.exe 더블클릭)
   ↓
scripts\make_release.bat 1.0   (배포용 ZIP 이 필요할 때만)
```

호출 관계:

```
setup.bat ──────────────► scripts\env.bat
build.bat ──────────────► scripts\env.bat
          └─(릴리스)────► scripts\deploy.bat ──► scripts\env.bat
scripts\make_release.bat ► scripts\env.bat
                         └► scripts\deploy.bat <임시폴더>
```

---

## 1. `setup.bat` — 개발 도구 설치 (처음 한 번)

- 먼저 `scripts\env.bat` 로 Qt·MinGW 를 찾아보고, **이미 있으면 아무것도 하지 않고 끝냅니다.**
- 없으면 다음 순서로 설치합니다.
  1. **Python** 확인 (`py -3` 또는 `python`). 없으면 `winget` 으로 Python 3.12 설치 후
     *새 터미널에서 다시 실행하라*고 안내하고 종료(코드 2).
  2. `%LOCALAPPDATA%\AutoDraft\aqt-venv` 에 가상환경을 만들고 **aqtinstall**(명령줄 Qt 설치기) 설치.
  3. **Qt 6.10.3** (`win64_mingw`) 설치 — 필요한 모듈만: `qtbase`, `qtdeclarative`, `qttools`(windeployqt), `qttranslations`.
  4. **MinGW 13.1** 컴파일러(`tools_mingw1310`) 설치.
- 설치 위치: 기본 `C:\Qt`. 환경 변수 `AUTODRAFT_QT_BASE` 로 바꿀 수 있습니다(예: `D:\Qt`).
- 버전을 바꾸려면 파일 위쪽의 `SETUP_QT_VERSION`, `SETUP_MINGW_TOOL`, `SETUP_MINGW_ID` 를 고칩니다.
- 내려받는 양이 수백 MB 라 시간이 걸립니다.

| 종료 코드 | 의미 |
|---|---|
| 0 | 설치 완료 또는 이미 설치됨 |
| 1 | 실패 (venv / pip / Qt / 컴파일러 설치 실패, 인터넷 확인) |
| 2 | Python 을 막 설치함 → 새 터미널에서 다시 실행 |

## 2. `build.bat` — 빌드 + 실행 폴더 만들기

```
build.bat          릴리스 빌드 + AutoDraft\ 실행 폴더 + 바로가기
build.bat debug    디버그 빌드만
```

**릴리스(기본)**
1. `scripts\env.bat` 로 Qt·MinGW 를 PATH 에 추가 (없으면 "setup.bat 먼저 실행" 안내).
2. `build\` 폴더에서 `qmake ..\AutoDraftGit.pro -spec win32-g++` 실행.
3. `mingw32-make -j<CPU 코어 수> release` 로 컴파일 → `build\release\AutoDraftGit.exe`.
4. `scripts\deploy.bat` 로 `AutoDraft\` 실행 폴더를 만듭니다.
5. 프로젝트 폴더에 **`AutoDraft.lnk` 바로가기**를 만듭니다(대상: `AutoDraft\AutoDraft.exe`).

**디버그 (`debug` 인자)**
- `CONFIG+=debug` 로 qmake → `mingw32-make debug` → `build\debug\AutoDraftGit.exe`.
- 실행 폴더(`AutoDraft\`)나 바로가기는 만들지 않습니다. 디버깅용입니다.

참고
- 첫 빌드는 오래 걸리고, 이후에는 바뀐 파일만 다시 컴파일합니다.
- `.cpp/.h` 를 추가해 `AutoDraftGit.pro` 가 바뀌면 qmake 가 알아서 다시 돌아갑니다
  (새 파일은 `.pro` 에 꼭 추가해야 합니다).
- 종료 코드: 0 성공, 1 실패, **3 = AutoDraft 가 실행 중이라 새 버전을 반영 못 함**(아래 deploy 참고).

## 3. `run.bat` — 실행

- `AutoDraft\AutoDraft.exe` 를 실행합니다(작업 폴더도 `AutoDraft\`).
- 이 폴더에는 Qt DLL 이 모두 들어 있으므로 **Qt 가 설치되지 않은 PC 에서도 실행**됩니다.
- exe 가 없으면 "build.bat 먼저 실행" 안내 후 종료(코드 1).
- 바로가기 `AutoDraft.lnk` 나 `AutoDraft\AutoDraft.exe` 를 더블클릭해도 같습니다.

## 4. `scripts\env.bat` — 공용 환경 설정 (직접 실행하지 않음)

- 다른 bat 이 `call` 로 불러 쓰는 공용 스크립트입니다.
- 찾는 순서: 환경 변수 `AUTODRAFT_QT_BASE` → 없으면 `C:\Qt`.
- 그 아래에서
  - `6.*\mingw_64\bin\qmake.exe` 가 있는 Qt 폴더 (이름이 큰 버전 우선)
  - `Tools\mingw*_64\bin\g++.exe` 가 있는 컴파일러 폴더
  를 찾아 `AD_QT_DIR`, `AD_MINGW_DIR` 로 정하고 두 `bin` 을 PATH 맨 앞에 넣습니다.
- 둘 중 하나라도 없으면 errorlevel 1 로 끝나고, 호출한 bat 이 "setup.bat 먼저" 를 안내합니다.
- 여러 Qt 6 버전이 깔려 있으면 **폴더 이름이 가장 큰 것**(예: 6.11.0 > 6.10.3)이 쓰입니다.

## 5. `scripts\deploy.bat` — 실행 폴더 만들기 (직접 실행하지 않음)

```
deploy.bat              → <프로젝트>\AutoDraft\
deploy.bat <폴더>       → 지정한 폴더 (make_release.bat 이 사용)
```

1. `build\release\AutoDraftGit.exe` 를 `<출력>\AutoDraft.exe` 로 복사.
2. `windeployqt --release --compiler-runtime ...` 로 Qt DLL·플러그인·MinGW 런타임 복사
   (번역·Quick·D3D 컴파일러·소프트웨어 OpenGL 은 제외).
3. Qt 대화상자 한국어 번역 `qt_ko.qm` 을 `translations\` 로 복사.
4. 리소스 복사
   - `blocks\`, `frames\` → 전체 복사
   - `tools\*.exe` → 변환기 실행 파일만 (예: `dwg2dxf.exe`, `dxf2dwg.exe`)
   - `version.txt` → 제목 표시줄·홈 화면에 나오는 제목/버전 문자열 (있을 때만, 항상 최신으로 덮어씀)
   - `Data\` → **없는 파일만 추가, 기존 파일은 덮어쓰지 않음** (사용자가 만든 프리셋 보호)

**AutoDraft 가 실행 중일 때**
- exe 파일이 잠겨 복사에 실패하면 `build\.deploy_pending` 표시 파일을 만들고
  `AUTODRAFT_RUNNING` 메시지와 함께 **종료 코드 3** 으로 끝납니다.
- AutoDraft 를 닫고 다시 빌드하면 반영되고, 표시 파일은 지워집니다.

## 6. `scripts\make_release.bat` — 배포용 ZIP

```
scripts\make_release.bat 1.0   → release_out\AutoDraft-v1.0-win64.zip
scripts\make_release.bat       → release_out\AutoDraft-<yyyymmdd>-win64.zip
```

1. 릴리스 빌드 (`build.bat` 과 같은 qmake + mingw32-make).
2. `release_out\stage\` 를 지우고 새로 만든 뒤 `deploy.bat release_out\stage\AutoDraft` 로 파일 수집.
3. `scripts\release_files\README.txt`, `TERMS.txt`, 루트의 `NOTICE.md` 를 함께 넣음.
4. Windows 내장 `tar.exe` 로 ZIP 생성, SHA256 값을 `<zip>.sha256.txt` 에 저장.
5. 완료 후 GitHub 공개 릴리스 저장소의 Releases 에 올리라고 안내합니다.

참고
- 내 `AutoDraft\` 실행 폴더가 아니라 **소스 트리에서 새로 만들기 때문에 개인 데이터가 섞이지 않습니다.**
- `release_out\` 는 `.gitignore` 에 들어 있어 커밋되지 않습니다.

## 7. `translations\build_translations.bat` — 영문 번역 갱신

1. `lupdate` : 소스의 `tr()` / `translate()` 문자열을 모아 `translations\autodraft_en.ts` 를 갱신
   (기존 번역은 유지, 쓰이지 않는 항목은 제거 `-no-obsolete`).
2. `lrelease` : `autodraft_en.ts` → `autodraft_en.qm` 컴파일.
3. `.qm` 은 `translations.qrc`(`:/i18n/`)로 exe 에 포함되므로, 실행 후 **앱을 다시 빌드**해야 반영됩니다.

참고
- Qt 위치는 다른 bat 처럼 `scripts\env.bat` 로 찾습니다(`AUTODRAFT_QT_BASE` 또는 `C:\Qt`, 가장 높은 6.x).
  Qt 가 없으면 "setup.bat 먼저" 안내 후 종료(코드 1).
- 프로젝트 파일은 `AutoDraftGit.pro` 를 읽습니다.
- `lupdate` 가 ".pro 전달은 deprecated" 경고를 내지만 정상 동작합니다.
- 새로 생긴 문구는 `.ts` 에 번역 없이 추가되므로, Qt Linguist 등으로 번역을 채운 뒤 다시 실행해야 `.qm` 에 들어갑니다.

---

## 빌드 결과물 위치 (모두 `.gitignore` 대상)

| 경로 | 내용 |
|---|---|
| `build\` | qmake/make 중간 파일, `.deploy_pending` 등 표시 파일 |
| `build\release\AutoDraftGit.exe` | 릴리스 exe (원본) |
| `build\debug\AutoDraftGit.exe` | 디버그 exe |
| `AutoDraft\` | 독립 실행 폴더 (Qt 없이 실행 가능) |
| `AutoDraft.lnk` | 실행 폴더 바로가기 |
| `release_out\` | 배포 ZIP 과 SHA256 |

## 관련 파일

- `scripts\auto_build.ps1` — bat 은 아니지만, Claude 가 응답을 마칠 때(Stop 훅, `.claude\settings.json`)
  소스가 바뀌었으면 자동으로 빌드하고 `AutoDraft\` 를 갱신하는 PowerShell 스크립트입니다.
- `START_HERE.md` — 처음 사용하는 사람을 위한 전체 안내.
