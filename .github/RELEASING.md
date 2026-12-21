# ForgeType 배포 절차

## 새 작업 폴더 설정

공개 저장소를 새로 복제할 때마다 **해당 로컬 저장소에서만** 팀 명의로 커밋하도록 설정합니다. 아래 주소는 이메일을 받지 않는 표기용 주소입니다. GitHub 웹 편집기에서 직접 커밋하면 로그인한 계정이 다시 표시될 수 있습니다.

```powershell
git config --local user.name SYNKY-Dev
git config --local user.email forgetype@synky-dev.invalid
git var GIT_AUTHOR_IDENT
git var GIT_COMMITTER_IDENT
```

작성자와 커미터 모두 팀 명의인지 확인합니다. 이 설정은 GitHub 로그인이나 푸시 권한을 바꾸지 않습니다. 푸시와 워크플로 실행을 요청한 계정은 GitHub 활동 내역과 Actions에서 보일 수 있습니다.

## 새 버전 준비

1. 설치기, 플러그인, 빌드 스크립트, `tools/package.py`의 `VERSION`, 안내서와 README의 버전을 맞춥니다. 이전 DLL의 업그레이드 경로를 확인합니다. 원본 녹음, 프로필, 입력 기록은 추가하지 않습니다.
2. 변경 사항을 `main`에 반영합니다. [ForgeType release](https://github.com/SYNKY-Dev/ForgeType/actions/workflows/release.yml)에서 **Run workflow → main**으로 시험합니다. Windows에서 컴파일, 자동 검사와 ZIP 생성을 수행합니다. 수동 실행은 공개 릴리스를 만들지 않습니다.
3. `main`에서 검사한 커밋의 작성자와 버전을 다시 확인합니다. 그 커밋에 새 태그를 붙여 푸시하면 자동으로 배포합니다. 아래 예시의 버전은 실제 새 버전으로 교체하세요.

```powershell
git switch main
git pull --ff-only
git log -1 --format="%H %an <%ae> %cn <%ce>"
$version = '0.14.0-beta.2'
git tag "v$version"
git push origin "refs/tags/v$version"
```

`v숫자.숫자.숫자`는 정식 릴리스로, `-alpha.1`, `-beta.1`, `-rc.1` 같은 접미사가 있으면 사전 릴리스로 배포합니다. 설치 ZIP의 버전이 태그와 일치해야 합니다.

## 공개 확인과 실패 처리

- Windows 빌드는 읽기 권한만 사용합니다. 별도 게시 작업이 빌드 산출물을 실행하지 않고 ZIP과 설치기의 SHA-256을 대조합니다. 게시에는 GitHub가 실행마다 발급하는 `GITHUB_TOKEN`을 씁니다. 개인 토큰을 추가할 필요가 없습니다.
- 게시 작업은 태그가 가리키는 커밋이 `main` 이력에 있는지 확인하고, 같은 태그의 기존 초안이나 릴리스가 있으면 중단합니다. 새 초안의 게시자와 업로더가 모두 `github-actions[bot]`이고 파일 검증을 통과한 뒤 공개합니다.
- [릴리스 목록](https://github.com/SYNKY-Dev/ForgeType/releases)에서 로그아웃 상태로 ZIP을 받고 게시자와 SHA-256을 확인합니다. GitHub가 자동 생성하는 소스 압축 파일과 OBS 설치 ZIP을 구분하세요.
- 실패하면 Actions 로그와 비공개 초안의 상태를 먼저 확인하세요. 이미 공개된 태그는 재사용하지 않습니다. 수정한 코드를 배포할 때는 버전을 올리고 새 태그로 시작합니다.
