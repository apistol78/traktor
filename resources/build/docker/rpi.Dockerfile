# Cross compile environment for 64-bit Raspberry Pi OS (Trixie).
FROM debian:trixie-slim

ARG LLVM_VERSION=22

RUN dpkg --add-architecture arm64 \
	&& apt-get update \
	&& apt-get install -y --no-install-recommends ca-certificates \
	&& rm -rf /var/lib/apt/lists/*

ADD --chmod=644 https://apt.llvm.org/llvm-snapshot.gpg.key /etc/apt/keyrings/llvm.asc
RUN echo "deb [arch=amd64 signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/trixie/ llvm-toolchain-trixie-${LLVM_VERSION} main" > /etc/apt/sources.list.d/llvm.list

# Host tools, then target libraries.
RUN apt-get update \
	&& apt-get install -y --no-install-recommends \
		clang-${LLVM_VERSION} \
		lld-${LLVM_VERSION} \
		llvm-${LLVM_VERSION} \
		g++-aarch64-linux-gnu \
		libstdc++6 \
		libuuid1 \
		make \
		pkg-config \
		glslang-dev:arm64 \
		libasound2-dev:arm64 \
		libcairo2-dev:arm64 \
		libdecor-0-dev:arm64 \
		libfontconfig-dev:arm64 \
		libopenal-dev:arm64 \
		libpulse-dev:arm64 \
		libspirv-cross-c-shared-dev:arm64 \
		libvulkan-dev:arm64 \
		libwayland-dev:arm64 \
		libx11-dev:arm64 \
		libxi-dev:arm64 \
		libxkbcommon-dev:arm64 \
		libxrandr-dev:arm64 \
		spirv-tools:arm64 \
		uuid-dev:arm64 \
	&& rm -rf /var/lib/apt/lists/*

ENV PATH=/usr/lib/llvm-${LLVM_VERSION}/bin:$PATH
