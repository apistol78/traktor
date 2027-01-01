#!/bin/bash
set -e

# Source environment configuration.
. "`dirname \"$BASH_SOURCE\"`/../config.sh"

# Create cross compile image; override clang version with LLVM_VERSION.
docker build \
	${LLVM_VERSION:+--build-arg LLVM_VERSION=$LLVM_VERSION} \
	-t traktor-rpi \
	-f "$TRAKTOR_HOME/resources/build/docker/rpi.Dockerfile" \
	"$TRAKTOR_HOME/resources/build/docker"

# Generated makefiles contain absolute paths, thus mount at same location.
docker run --rm \
	--user `id -u`:`id -g` \
	-e HOME=/tmp \
	-e MAKEFLAGS="${MAKEFLAGS:--j`nproc`}" \
	-v "$TRAKTOR_HOME:$TRAKTOR_HOME" \
	traktor-rpi \
	"$TRAKTOR_HOME/scripts/autobuild/autobuild-latest-rpi.sh" "$@"
