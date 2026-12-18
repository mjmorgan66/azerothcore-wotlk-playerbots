#!/bin/bash

# Builds the AzerothCore images and publishes them for the k3s chart.
# docker compose names images acore/ac-wotlk-*:$TAG. The chart pulls
# registry.home/wow/*-playerbots-with-auctionhouse:$TAG, so retag
# before pushing. Compose does not create those registry names itself.

# EDIT .dockerignore and REMOVE references to env folder

set -euo pipefail

TAG="${TAG:-1.4}"
REGISTRY="${REGISTRY:-registry.home/wow}"

export DOCKER_IMAGE_TAG="$TAG"

docker compose build

# Preload image for empty etc/modules volumes. See Dockerfile-db-init.
DATA_INIT_IMAGE="$REGISTRY/wotlk-env-data-import-playerbots-with-auctionhouse:$TAG"
docker build . -f Dockerfile-db-init -t "$DATA_INIT_IMAGE"

# Compose image name -> chart image name.
declare -A IMAGES=(
    ["acore/ac-wotlk-authserver:$TAG"]="$REGISTRY/ac-wotlk-authserver-playerbots-with-auctionhouse:$TAG"
    ["acore/ac-wotlk-worldserver:$TAG"]="$REGISTRY/ac-wotlk-worldserver-playerbots-with-auctionhouse:$TAG"
    ["acore/ac-wotlk-client-data:$TAG"]="$REGISTRY/ac-wotlk-client-data-playerbots-with-auctionhouse:$TAG"
    ["acore/ac-wotlk-db-import:$TAG"]="$REGISTRY/wotlk-env-db-import-playerbots-with-auctionhouse:$TAG"
)

for source in "${!IMAGES[@]}"; do
    target="${IMAGES[$source]}"
    docker tag "$source" "$target"
    docker push "$target"
done

docker push "$DATA_INIT_IMAGE"
