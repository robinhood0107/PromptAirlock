FROM --platform=linux/amd64 debian:trixie-20261123-slim@sha256:ab3b3c8c5159eebfca4376430132d53c4d425f869c765ecbe47177a030da575d AS runtime

RUN apt-get update \
    && apt-get install -y --no-install-recommends libstdc++6=14.2.0-19 \
       libc6=2.41-12+deb13u6 libc-bin=2.41-12+deb13u6 \
       libssl3t64=3.5.10-1~deb13u1 openssl-provider-legacy=3.5.10-1~deb13u1 \
    && rm -rf /var/lib/apt/lists/* \
    && mkdir -p /opt/prompt-airlock/share/licenses/debian/libstdc++6 \
    && cp /usr/share/doc/libstdc++6/copyright /opt/prompt-airlock/share/licenses/debian/libstdc++6/ \
    && mkdir -p /var/lib/prompt-airlock/audit \
    && chmod 700 /var/lib/prompt-airlock/audit \
    && chown -R 1000:1000 /var/lib/prompt-airlock

COPY --chmod=0755 deploy/gateway/entrypoint.sh /usr/local/bin/prompt-airlock-entrypoint
COPY --chmod=u=rwX,go=rX deploy/gateway/portainer/ /opt/prompt-airlock/portainer/
COPY --chmod=0644 deploy/librechat/librechat.yaml deploy/librechat/mongo-init.js /opt/prompt-airlock/portainer/

ENV LD_LIBRARY_PATH=/opt/prompt-airlock/lib

WORKDIR /var/lib/prompt-airlock
USER 1000:1000
ENTRYPOINT ["/usr/local/bin/prompt-airlock-entrypoint"]
CMD ["serve", "/var/lib/prompt-airlock/config.json"]

# 공개 대상으로 쓰는 단계에는 모델 디렉터리를 복사하지 않습니다.
FROM runtime AS model-mount
COPY --chown=0:0 deploy/gateway/dist/bin/ /opt/prompt-airlock/bin/
COPY --chown=0:0 deploy/gateway/dist/lib/ /opt/prompt-airlock/lib/
COPY --chown=0:0 deploy/gateway/dist/libexec/ /opt/prompt-airlock/libexec/
COPY --chown=0:0 deploy/gateway/dist/share/licenses/ /opt/prompt-airlock/share/licenses/
COPY --chown=0:0 deploy/gateway/dist/manifest.sha256 deploy/gateway/dist/prompt-airlock.service deploy/gateway/dist/start.sh /opt/prompt-airlock/

# 기존 로컬 빌드는 운영자가 직접 준비한 모델을 사용합니다.
FROM model-mount AS bundled
COPY --chown=0:0 deploy/gateway/dist/share/models/ /opt/prompt-airlock/share/models/
