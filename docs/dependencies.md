# 외부 의존성과 라이선스

이 저장소가 쓰는 외부 라이브러리와 그 판, 라이선스, 연결 방식을 적습니다. 프로젝트 라이선스(AGPL-3.0-only)와 함께 배포할 수 있는지를 의존성을 들일 때 확인했고, 새 의존성을 더할 때마다 이 표에 한 줄씩 더합니다.

- C++ 의존성은 vcpkg manifest(`vcpkg.json`)와 baseline `19780d9cdf84d0944cf9a318666703b89ab6629c` 로 판을 고정합니다(ADR 0005).
- Rust 의존성은 `vault/Cargo.lock` 으로 판과 해시를 고정하고 `--locked` 로만 빌드합니다.
- 배포 묶음을 만들 때(ADR 0012) 각 라이브러리의 저작권·라이선스 고지를 함께 넣습니다. Apache-2.0 라이브러리는 NOTICE 내용도 넣습니다.
- 상용 라이선스도 함께 제공하므로(ADR 0024) 제품 코드와 배포 묶음에는 허용적 라이선스만 들입니다. GPL·AGPL·LGPL·MPL 계열과 비상업 조건 모델·데이터는 넣지 않습니다.
- OpenSSL 3 은 Apache-2.0 이라 AGPL-3.0 과 함께 배포할 수 있습니다(OpenSSL 1.x 의 이전 라이선스 문제는 3.0 부터 없습니다).

## C++ (vcpkg)

| 라이브러리 | 판 | 라이선스 | 쓰는 곳 | 연결 방식 |
|---|---|---|---|---|
| utf8proc | 2.12.0 | MIT | `src/detect`(NFKC 정규화) | Windows DLL, Linux 정적 |
| protobuf(libprotobuf, protoc) | 6.33.4 | BSD-3-Clause | `src/vault_client`(Vault 통신 형식), protoc 는 빌드 때 C++·Rust 코드 생성만 | Windows DLL, Linux 정적 |
| abseil(protobuf 가 씀) | 20260107.1 | Apache-2.0 | protobuf 내부 | Windows DLL, Linux 정적 |
| utf8-range(protobuf 가 씀) | 6.33.4 | MIT | protobuf 내부 | 정적 |
| boost-asio(와 Boost 하위 라이브러리) | 1.92.0 | BSL-1.0 | `src/vault_client`(Named Pipe·UDS 입출력) | 대부분 헤더, 일부 하위 라이브러리 링크 |
| boost-beast | 1.92.0 | BSL-1.0 | `src/gateway`(HTTPS 서버) | 헤더만 |
| OpenSSL | 3.6.5 | Apache-2.0 | `src/tls`(TLS 협상 범위, ADR 0014), `src/gateway`(HTTPS 입출력) | Windows DLL, Linux 정적 |
| nlohmann-json | 3.12.0 | MIT | `src/ner`(tokenizer.json 읽기), `src/gateway`(설정·오류 응답, ADR 0020), `src/audit`(감사 기록) | 헤더만 |
| libzip | 1.11.4 | BSD-3-Clause | `src/extract`(문서 추출 실행 파일만, zip 읽기, 기본 기능 끔: bzip2·AES 없음, ADR 0028) | Windows DLL, Linux 정적 |
| Expat | 2.8.5 | MIT(일부 파일 CC0-1.0) | `src/extract`(문서 XML 스트림 해석, DOCTYPE·개체 선언 거부) | Windows DLL, Linux 정적 |
| zlib | 1.3.2 | Zlib | libzip 의 deflate 풀기, hwp 본문 풀기 | Windows DLL, Linux 정적 |
| gtest | 1.18.0 | BSD-3-Clause | 시험만 | 배포하지 않음 |
| sentencepiece | 0.2.1 | Apache-2.0 | `tests/measure` 의 문장 판별 후보 측정만(vcpkg 기능 `sentence-spike`, 기본 빌드에 없음, ADR 0022) | 배포하지 않음(정적, 측정 도구에만) |

## 우리가 소스에서 빌드하는 것

| 이름 | 판 | 라이선스 | 쓰는 곳 | 연결 방식 |
|---|---|---|---|---|
| PDFium(함께 들어오는 코드는 THIRD_PARTY_NOTICES.md 표) | 커밋 b75764a1def138ff0f308c637865f195774ccdc4 | BSD-3-Clause, 함께 들어오는 코드는 모두 허용적 라이선스 | `src/extract/pdf.cpp`(PDF 글자 층, 추출 실행 파일만) | 정적. 저장소 밖에서 depot_tools 로 빌드(결정 #229, Python 은 이 빌드에만), `PA_PDFIUM_DIR` 로 넘기고 라이브러리 SHA-256 을 `cmake/Pdfium.cmake` 에 고정. 주지 않으면 PDF 는 거절 |

## 공식 배포본과 모델(CMake 가 고정 해시로 받음)

vcpkg 포트가 아니라 고정 주소에서 받아 SHA-256 을 확인한 뒤에만 씁니다(ADR 0005, 0006). 실행 중에는 내려받지 않습니다.

| 이름 | 판 | 라이선스 | 쓰는 곳 | 연결 방식 |
|---|---|---|---|---|
| ONNX Runtime(공식 배포본, Windows x64·Linux x64) | 1.30.0 | MIT | `src/ner`(NER 추론, CPU) | 공유 라이브러리(`cmake/OnnxRuntime.cmake`) |
| NER 모델 `atonlee/koelectra-ko-pii-ner`(model.onnx fp32, tokenizer.json, config.json) | 커밋 `1e75c01e707232401883cf364151bbe2e560c708` | Apache-2.0 | `src/ner`(사람·기관 이름 찾기) | 데이터 파일, 실행 파일 옆 `models/ner/`(`cmake/NerModel.cmake`) |

- 배포 묶음에는 ONNX Runtime 의 ThirdPartyNotices 와 모델 출처·저작자 고지를 함께 넣습니다(`THIRD_PARTY_NOTICES.md`).
- ONNX Runtime 1.30.0의 GitHub 배포처에 연결하지 못하면 공식 NuGet `Microsoft.ML.OnnxRuntime` 같은 판을 사용합니다. 패키지 SHA-256은 `30df119bd9164eaa187666d93147448fdd4a9a1a3caf83f1505daf7af2d1c5d2`입니다. 네이티브 라이브러리 6개는 기존 Windows·Linux 배포본과 바이트가 같고, 공통 헤더와 고지는 줄바꿈을 제외하면 같습니다. .NET 코드는 연결하거나 배포하지 않습니다.
- 모델 학습 데이터와 바탕 모델 조건은 #198 에서 원문으로 확인했습니다. 남은 것은 바탕 모델 사전학습 자료(모두의 말뭉치)의 결과물 공개 승인 여부 하나이며, 배포 전에 문의합니다(#102).

## 배포 묶음에 넣지 않는 모델

| 이름 | 판 | 라이선스 | 쓰는 곳 | 메모 |
|---|---|---|---|---|
| 문장 판별기(바탕 `beomi/KcELECTRA-base-v2022` 를 미세조정) | `classifier.json` SHA-256 `9876ee49…` | 바탕 MIT | `src/ner/sentence_classifier.cpp`(설정 `sentence_warn` 을 켤 때만) | 기본 꺼짐(ADR 0025). 바탕 사전학습 자료가 제작자가 모은 뉴스 댓글이라, 다시 채택하려면 조건을 따로 판단합니다(#198) |

## 오프라인 학습 도구(Python, `training/`)

문장 판별기 실험과 학습에만 씁니다(결정 #174). 제품 빌드·CI 빌드·런타임·배포 묶음에는 들어가지 않습니다. 직접 판은 `training/requirements.txt`로 확인하고, 전이 패키지와 wheel 해시는 [격리 학습 환경 안내](../training/README.md)와 같은 디렉터리의 잠금 파일을 사용합니다.

| 패키지 | 판 | 라이선스 | 쓰는 곳 |
|---|---|---|---|
| numpy | 2.5.1 | BSD-3-Clause | 분류기 학습, 평가 계산 |
| onnxruntime | 1.30.0 | MIT | 후보 모델 문장 벡터(C++ 과 같은 판) |
| tokenizers | 0.22.2 | Apache-2.0 | 후보 모델 tokenizer.json 읽기 |
| torch(CUDA 12.8 판) | 2.10.0 | BSD-3-Clause | 바탕 모델 전체 미세조정 |
| transformers | 5.3.0 | Apache-2.0 | 바탕 모델 불러오기, 분류 머리 |
| safetensors | 0.7.0 | Apache-2.0 | 가중치 파일 읽기 |
| onnx | 1.19.1 | Apache-2.0 | 미세조정 모델 ONNX 내보내기 |

## Rust Vault(`vault/crates/prompt-airlock-vault`)

직접 쓰는 crate

| crate | 판 | 라이선스 | 쓰는 곳 | 연결 방식 |
|---|---|---|---|---|
| tokio | 1.53.2 | MIT | 비동기 입출력(Named Pipe, UDS) | Vault 실행 파일에 정적 |
| prost | 0.14.4 | Apache-2.0 | 통신 형식(protobuf) 읽기·쓰기 | 정적 |
| bytes | 1.12.1 | MIT | 프레임 버퍼 | 정적 |
| zeroize | 1.9.0 | Apache-2.0 OR MIT | 원문·비밀값 지우기, 지우는 할당기 | 정적 |
| getrandom | 0.4.3 | MIT OR Apache-2.0 | token·범위 id·비밀값 난수(운영체제 CSPRNG) | 정적 |
| windows-sys | 0.61.2 | MIT OR Apache-2.0 | Windows 파이프 보안 설명자(현재 사용자 DACL) | 정적(Windows) |
| prost-build | 0.14.4 | Apache-2.0 | 빌드 때 `proto/vault_v1.proto` 에서 Rust 코드 생성 | 실행 파일에 들어가지 않음 |

간접 crate

- 실행 파일에 들어가는 것: mio 1.2.4(MIT), socket2 0.6.5(MIT OR Apache-2.0), pin-project-lite 0.2.17(Apache-2.0 OR MIT), cfg-if 1.0.5(MIT OR Apache-2.0), libc 0.2.190(MIT OR Apache-2.0, Linux), windows-link 0.2.1(MIT OR Apache-2.0, Windows).
- 빌드 때만 쓰고 실행 파일에 들어가지 않는 것: prost-derive, prost-types, tokio-macros, proc-macro2, quote, syn, unicode-ident, regex 와 그 하위 crate, petgraph, itertools, indexmap, hashbrown, multimap, heck, prettyplease, tempfile, either, log, once_cell, fixedbitset, equivalent, foldhash, fastrand, anyhow. 라이선스는 모두 MIT, Apache-2.0, 또는 그 둘 가운데 선택이고, unicode-ident 는 Unicode-3.0 이 더해지고 foldhash 는 Zlib 입니다.
- 정확한 판과 해시는 `vault/Cargo.lock` 이 원본입니다.

## 판단

- 위 라이선스(MIT, BSD-3-Clause, BSL-1.0, Apache-2.0, Zlib, Unicode-3.0)는 모두 AGPL-3.0 프로젝트와 함께 배포할 수 있는 허용형 라이선스입니다.
- 강한 copyleft 라이선스(GPL, LGPL 단독)를 요구하는 의존성은 없습니다. 선택지에 LGPL 이 들어 있는 crate(r-efi)는 지원 대상 플랫폼에서 컴파일되지 않아 lock 에만 있습니다.
## 외부에서 직접 가져오는 선택적 컨테이너

아래 컨테이너는 개발·운영자가 compose 실행 때 공식 registry에서 직접 가져옵니다. 저장소, Gateway 실행 파일, 제품 배포 묶음에는 포함되지 않으며 이미지는 수정하지 않습니다.

| 이름 | 판 | manifest digest | 라이선스 | 경계 |
|---|---|---|---|---|
| LibreChat 공식 OCI 이미지 | v0.8.9 (upstream prerelease) | `sha256:4a3967a47031c1fdba8302a6a341be7671101e40b617f7934ba25aac69fcea2b` | MIT | 선택적 로컬 웹 앱, 운영자가 직접 pull |
| MongoDB Community 공식 OCI 이미지 | 8.0.20 | `sha256:098862b1339f031900ca66cf8fef799e616d6324fa41b9a263f2ec899552c1ef` | SSPL-1.0 | 선택적 DB, 운영자가 직접 pull, 제품 배포에 포함하지 않음 |

LibreChat의 이미지 digest는 승인된 `deploy/librechat/compose.yaml` API 필드와 공식 registry manifest를 대조했습니다. MongoDB digest도 공식 8.0.20 manifest와 대조했습니다. 두 컨테이너는 Prompt Airlock 코드에 링크되지 않습니다. MongoDB의 SSPL 배포물은 제품 배포에 복제하지 않으며, 운영자는 이미지를 별도로 받아 해당 라이선스 조건을 확인해야 합니다.
