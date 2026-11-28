# 제3자 고지

Prompt Airlock 배포 묶음에 함께 들어가는 다른 사람의 라이브러리, 모델, 데이터와 그 라이선스입니다. 판과 쓰는 곳은 [docs/dependencies.md](docs/dependencies.md)가 원본이고, 이 문서는 고지 의무를 지키기 위한 목록입니다.

배포 묶음(ADR 0012, 0024)을 만들 때 각 항목의 라이선스 전문과 저작권 표시를 그 판의 원본 파일에서 그대로 옮겨 이 문서 뒤에 붙입니다. Apache-2.0 항목은 NOTICE 파일이 있으면 그 내용도 붙입니다. 시험에만 쓰는 것(gtest, sentencepiece)과 빌드 때만 쓰는 것(protoc, prost-build 와 그 하위 crate)은 배포 묶음에 들어가지 않아 여기에 적지 않습니다.

## 라이브러리

| 이름 | 판 | 라이선스 | 출처 |
|---|---|---|---|
| utf8proc | 2.12.0 | MIT | https://github.com/JuliaStrings/utf8proc |
| Protocol Buffers(libprotobuf) | 6.33.4 | BSD-3-Clause | https://github.com/protocolbuffers/protobuf |
| utf8_range(protobuf 안) | 6.33.4 | MIT | https://github.com/protocolbuffers/protobuf |
| Abseil | 20260107.1 | Apache-2.0 | https://github.com/abseil/abseil-cpp |
| Boost(Asio, Beast 와 하위 라이브러리) | 1.92.0 | BSL-1.0 | https://www.boost.org |
| OpenSSL | 3.6.5 | Apache-2.0 | https://www.openssl.org |
| JSON for Modern C++(nlohmann-json) | 3.12.0 | MIT | https://github.com/nlohmann/json |
| libzip | 1.11.4 | BSD-3-Clause | https://libzip.org |
| Expat | 2.8.5 | MIT | https://github.com/libexpat/libexpat |
| zlib | 1.3.2 | Zlib | https://zlib.net |
| ONNX Runtime(공식 배포본) | 1.30.0 | MIT, 배포본의 ThirdPartyNotices.txt 를 함께 넣음 | https://github.com/microsoft/onnxruntime |
| tokio | 1.53.2 | MIT | https://github.com/tokio-rs/tokio |
| prost | 0.14.4 | Apache-2.0 | https://github.com/tokio-rs/prost |
| bytes | 1.12.1 | MIT | https://github.com/tokio-rs/bytes |
| zeroize | 1.9.0 | Apache-2.0 OR MIT | https://github.com/RustCrypto/utils |
| getrandom | 0.4.3 | MIT OR Apache-2.0 | https://github.com/rust-random/getrandom |
| windows-sys(Windows) | 0.61.2 | MIT OR Apache-2.0 | https://github.com/microsoft/windows-rs |
| mio | 1.2.4 | MIT | https://github.com/tokio-rs/mio |
| socket2 | 0.6.5 | MIT OR Apache-2.0 | https://github.com/rust-lang/socket2 |
| pin-project-lite | 0.2.17 | Apache-2.0 OR MIT | https://github.com/taiki-e/pin-project-lite |
| cfg-if | 1.0.5 | MIT OR Apache-2.0 | https://github.com/rust-lang/cfg-if |
| libc(Linux) | 0.2.190 | MIT OR Apache-2.0 | https://github.com/rust-lang/libc |
| windows-link(Windows) | 0.2.1 | MIT OR Apache-2.0 | https://github.com/microsoft/windows-rs |

ONNX Runtime은 공식 NuGet [Microsoft.ML.OnnxRuntime 1.30.0](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.30.0)도 대체 배포처로 사용합니다. 이 경로에서도 LICENSE와 ThirdPartyNotices.txt를 함께 보관하고, 제품에는 네이티브 라이브러리만 연결합니다.

## 문서 형식 공개 문서

- 본 제품은 한컴의 HWP 문서 파일(.hwp) 공개 문서를 참고하여 개발하였습니다.
  hwp 5.0 해석(`src/extract/hwp.cpp`)은 한컴이 공개한 HWP 5.0 형식 문서를 참고했습니다. 한컴의 공개 조건에 따라 이 문구를 제품의 설명서·도움말·소스에 함께 둡니다.

## PDFium 과 함께 들어오는 코드(추출 실행 파일에만 정적으로 링크)

PDFium 을 공식 소스(커밋 b75764a1def138ff0f308c637865f195774ccdc4)에서 빌드해 `prompt-airlock-extract` 에만 링크합니다(결정 #229). 빌드 설정에서 실제로 링크되는 코드와 라이선스는 아래와 같고, 배포 묶음에는 각 라이선스 원문을 함께 넣습니다.

| 이름 | 판 | 라이선스 |
|---|---|---|
| PDFium | b75764a1 | BSD-3-Clause |
| FreeType | VER-2-14-3 | FTL(FreeType License). Portions of this software are copyright (c) The FreeType Project (www.freetype.org). All rights reserved. |
| Little CMS(lcms2) | 2.19.1 | MIT |
| OpenJPEG | 2.5.4 | BSD-2-Clause |
| libjpeg-turbo | 3.1.0 | IJG, BSD-3-Clause |
| Anti-Grain Geometry | 2.3 | MIT |
| zlib(Chromium 판) | 1.3.2 | Zlib |
| Abseil | PDFium 판에 고정 | Apache-2.0 |
| Brotli | PDFium 판에 고정 | MIT |
| Dragonbox | 1.1.3 | Apache-2.0 with LLVM Exception 또는 BSL-1.0 |
| fast_float | 8.3.0 | MIT |
| HarfBuzz | 14.5.0 | MIT(Modern Variant) |
| Highway | PDFium 판에 고정 | Apache-2.0, BSD-3-Clause |
| ICU | 78.2 | Unicode-3.0, ICU, MIT, BSD-2/3-Clause, NAIST-2003, HPND |
| libyuv | 1974 | BSD-3-Clause |

## 모델

### NER 모델 koelectra-ko-pii-ner

- 파일: `model.onnx`(fp32), `tokenizer.json`, `config.json`. 바꾸지 않고 그대로 넣습니다.
- 출처: https://huggingface.co/atonlee/koelectra-ko-pii-ner, 커밋 `1e75c01e707232401883cf364151bbe2e560c708`
- 라이선스: Apache-2.0
- 바탕 모델: KoELECTRA-small-v3 discriminator(https://github.com/monologg/KoELECTRA, Apache-2.0). KoELECTRA-v3 사전학습에는 국립국어원 모두의 말뭉치가 쓰였습니다.
- 미세조정 데이터(CC BY 4.0, 모델 제작자가 밝힌 출처)
  - BCCard/pii-masking-openpii-finance(https://huggingface.co/datasets/BCCard/pii-masking-openpii-finance), CC BY 4.0. 원천 ai4privacy/pii-masking-openpii-1.5m(https://huggingface.co/datasets/ai4privacy/pii-masking-openpii-1.5m), CC BY 4.0.
  - townboy/korean-pii-dataset(https://huggingface.co/datasets/townboy/korean-pii-dataset), CC BY 4.0.
  - CC BY 4.0 전문: https://creativecommons.org/licenses/by/4.0/

이 저장소는 위 데이터를 받거나 다시 배포하지 않습니다. 모델 가중치만 씁니다.

## 함께 넣지 않는 것

- 문장 판별기 모델(ADR 0022, 0023)은 기본 꺼짐이고(ADR 0025) 배포 묶음에 넣지 않습니다. 설치하는 쪽이 따로 둔 파일을 설정으로 켤 때만 씁니다.
- 판별기 학습과 평가에 쓴 데이터셋은 저장소와 배포 묶음 어디에도 넣지 않습니다.
## 운영자가 별도로 가져오는 컨테이너

이 항목들은 Prompt Airlock 제품 배포 묶음에 들어가지 않습니다. 선택형 compose 경로를 쓰는 운영자가 공식 이미지와 아래 manifest digest를 직접 확인해 가져옵니다. 이미지는 수정·복제하지 않습니다.

| 이미지 | 판 | manifest digest | 라이선스 | 배포 경계 |
|---|---|---|---|---|
| LibreChat | v0.8.9 (upstream prerelease) | `sha256:4a3967a47031c1fdba8302a6a341be7671101e40b617f7934ba25aac69fcea2b` | MIT | 별도 pull; 제품 묶음에 포함하지 않음 |
| MongoDB Community Server | 8.0.20 | `sha256:098862b1339f031900ca66cf8fef799e616d6324fa41b9a263f2ec899552c1ef` | SSPL-1.0 | 별도 pull; 제품 묶음에 포함하지 않음 |

재현 구성과 운영 경계는 [LibreChat 배포 안내](deploy/librechat/README.md)에 있습니다. 위 이미지의 소스 주소는 승인된 Compose image 필드와 공식 manifest 기록에서 확인합니다.
