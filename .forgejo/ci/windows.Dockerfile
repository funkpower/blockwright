# The Windows CI job's image (.forgejo/workflows/ci.yml, job "windows"): the
# toolchain packaging/windows/README.md sets up, on the Linux runner. llvm-mingw
# cross-builds Blockwright for 64-bit Windows against Qt's own win64_llvm_mingw
# build, wixl (msitools) packages the MSI, and wine runs the test suite. Built
# on the runner's host by .forgejo/ci/build-image; the runner never pulls or
# builds it, so a job downloads no toolchain and no Qt. zlib, zstd and libzip
# are still fetched by packaging/windows/build-deps, which checks their
# SHA-256.
#
# QT_VERSION is the release's Qt (packaging/RELEASING.md § 7). Bump this
# image's rev in build-image and ci.yml when any ARG here changes.
ARG QT_VERSION=6.8.3
ARG LLVM_MINGW_VERSION=20261020
ARG LLVM_MINGW_SHA256=55064b60b991a1e1e8090b8c2f84e82b22cfe5903d12c159d65064cf5e8ae335

FROM archlinux:base-devel@sha256:624bdc7fc6615155d67bc34cf7146c0c9fd0e3c92943977da63a630e4ca49c30 AS tools
ARG QT_VERSION
ARG LLVM_MINGW_VERSION
ARG LLVM_MINGW_SHA256
RUN pacman -Syu --noconfirm --needed python curl xz && pacman -Scc --noconfirm
RUN curl -fsSLo /tmp/llvm-mingw.tar.xz \
      "https://github.com/mstorsjo/llvm-mingw/releases/download/$LLVM_MINGW_VERSION/llvm-mingw-$LLVM_MINGW_VERSION-ucrt-ubuntu-22.04-x86_64.tar.xz" \
 && echo "$LLVM_MINGW_SHA256  /tmp/llvm-mingw.tar.xz" | sha256sum -c - \
 && mkdir -p /opt/llvm-mingw \
 && tar -xJf /tmp/llvm-mingw.tar.xz -C /opt/llvm-mingw --strip-components=1 \
 && rm /tmp/llvm-mingw.tar.xz
RUN python -m venv /opt/aqt \
 && /opt/aqt/bin/pip install --no-cache-dir aqtinstall==3.3.0 \
 && /opt/aqt/bin/aqt install-qt -O /opt/qt windows desktop "$QT_VERSION" win64_llvm_mingw \
      -m qtimageformats qtpdf \
 && /opt/aqt/bin/aqt install-qt -O /opt/qt linux desktop "$QT_VERSION" linux_gcc_64 \
 && rm -rf /opt/qt/"$QT_VERSION"/*/doc /opt/qt/"$QT_VERSION"/*/qml

FROM archlinux:base-devel@sha256:624bdc7fc6615155d67bc34cf7146c0c9fd0e3c92943977da63a630e4ca49c30
ARG QT_VERSION
# wine runs the cross-built tests (CMake finds it and writes the build's
# wine-run); wixl and msiinfo make and read the MSI; noto-fonts is the sans
# family the configure step copies into the build's wine-fonts. A Windows Qt
# program makes windows even on the offscreen platform (its event dispatcher's
# message window), and wine needs an X display for those: the job runs wine
# under xvfb-run.
RUN pacman -Syu --noconfirm --needed \
      cmake ninja git python jq curl file perl xz util-linux \
      wine msitools noto-fonts xorg-server-xvfb xorg-xauth \
 && pacman -Scc --noconfirm
COPY --from=tools /opt/llvm-mingw /opt/llvm-mingw
COPY --from=tools /opt/qt /opt/qt
ENV QT_VERSION=$QT_VERSION \
    LLVM_MINGW=/opt/llvm-mingw \
    QT_WIN=/opt/qt/$QT_VERSION/llvm-mingw_64 \
    QT_HOST=/opt/qt/$QT_VERSION/gcc_64 \
    WINEDEBUG=-all

# The jobs run as this user, not root, as in the other images.
RUN useradd --create-home --uid 2000 --shell /bin/bash ci
USER ci
WORKDIR /home/ci
