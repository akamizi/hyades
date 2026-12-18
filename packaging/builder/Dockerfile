# SPDX-License-Identifier: EUPL-1.2
#
# A system with everything building needs already installed, so that Drone
# does not download it again at every release. BASE is the system, KIND
# what is built on it: deb (Debian, Ubuntu), rpm (Fedora) or appimage
# (Debian 12). Built and pushed by `make builders` (on a machine logged into r.keinpfusch.net); the Makefile's DEPS,
# RPM_DEPS or APPIMAGE_DEPS changed means a new BUILDER_TAG there and in
# .drone.yml.
ARG BASE
FROM ${BASE}
ARG KIND
ENV DEBIAN_FRONTEND=noninteractive
COPY Makefile /tmp/deps/Makefile
RUN set -e; cd /tmp/deps; \
    if command -v apt-get >/dev/null; then \
      printf 'Acquire::Retries "10";\nAcquire::http::Timeout "20";\nAcquire::https::Timeout "20";\n' > /etc/apt/apt.conf.d/80retries; \
      apt-get update -qq && apt-get install -y -qq make >/dev/null; \
    else \
      dnf install -y -q --setopt=retries=10 --setopt=timeout=20 make >/dev/null; \
    fi; \
    case "$KIND" in \
      deb) make deps ;; \
      rpm) make rpm-deps ;; \
      appimage) make deps appimage-deps ;; \
      *) echo "KIND must be deb, rpm or appimage"; exit 1 ;; \
    esac; \
    rm -rf /tmp/deps /var/lib/apt/lists/* /var/cache/dnf/*
