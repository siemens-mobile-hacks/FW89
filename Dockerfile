# SPDX-License-Identifier: MIT
FROM ubuntu:26.04

WORKDIR /fw89
COPY scripts/setup-toolchain.sh scripts/
COPY tools/requirements.txt tools/
COPY tools/fonts/package.json tools/fonts/pnpm-lock.yaml tools/fonts/
COPY tools/fw89img/package.json tools/fw89img/pnpm-lock.yaml tools/fw89img/
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        ca-certificates git build-essential file xz-utils zip \
    && scripts/setup-toolchain.sh \
    && rm -rf /var/lib/apt/lists/* /root/.cache

# Populate temporary volumes with the image's dependencies over the host checkout.
VOLUME ["/fw89/.venv", "/fw89/tools/fonts/node_modules", "/fw89/tools/fw89img/node_modules"]
ENV HOME=/tmp PATH="/fw89/.venv/bin:${PATH}"
ENTRYPOINT ["python3", "tools/kit.py"]
