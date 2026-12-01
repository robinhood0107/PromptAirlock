# 학습 환경 재현

오프라인 문장 판별 실험의 패키지 판과 파일 해시를 `uv.lock`에 기록합니다. 검증한 환경은 Windows x64, CPython 3.12.10, uv 0.11.3의 CPU 조합입니다.

## 설치와 확인

저장소 루트에서 학습 디렉터리로 이동해 별도 가상환경을 만듭니다.

```powershell
Set-Location training
uv lock --check --no-python-downloads
uv sync --locked --no-build --no-python-downloads --extra cpu
uv run --locked --no-sync --no-python-downloads -- python -B sentence/test_common.py
uv run --locked --no-sync --no-python-downloads -- python -B sentence/test_choose.py
```

`cpu`와 `cu128`은 서로 배타적입니다. CUDA 12.8의 wheel은 잠금에 포함돼 있으며 설치·GPU 검증은 별도입니다. 패키지 조사에는 PyPI와 지정 PyTorch 공식 인덱스를 사용합니다.

프로젝트의 합성 시험에 사용한 기준을 재현하려는 환경입니다. Dependabot에 열린 학습 의존성 경보를 [저장소 보안 탭](https://github.com/robinhood0107/PromptAirlock/security/dependabot)에서 확인하고, 확인되지 않은 모델 파일과 외부 입력은 이 테스트에 사용하지 않습니다. 제품 Gateway 빌드와 설치는 [제품 안내](../README.md)를 따릅니다.
