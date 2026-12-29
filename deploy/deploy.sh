#!/bin/bash
# Puts the ward and the surgeon in two Sprites.   deploy.sh ORG [OWNER/REPO]
# First: an SSH key registered with Fly, and an OpenRouter connector that Sprites
# labelled "brain" may use. For pull requests also a GitHub one, limited to the repo.
set -e
cd "$(dirname "$0")/.."
ORG=$1 REPO=$2
[ -n "$ORG" ] || { sed -n 2,4p "$0"; exit 1; }
api()  { ssh "$ORG@sprites.dev" "$@"; }
into() { ssh "$1--default--$ORG@sprites.dev" "$2"; }

for s in ward brain; do api sprite get $s > /dev/null 2>&1 || api sprite create $s --label $s; done
api sprite network-policy delete ward > /dev/null 2>&1 || true      # it needs its packages first

git archive HEAD | into ward  'mkdir -p boltmedic && tar x -C boltmedic'
git archive HEAD brain | into brain 'mkdir -p boltmedic && tar x -C boltmedic'

into ward 'sudo apt-get update -qq && sudo apt-get install -y -qq qemu-system-x86 clang lld llvm nasm python3 > /dev/null && cd boltmedic && ./build.sh'

into ward "sprite-env service register http --port 8080 --protocol http --env BELL=http://bell--brain.sprite.internal/ -- python3 \$HOME/boltmedic/ward/gateway.py" || true
into ward "sprite-env service register theatre --port 8081 --protocol http" || true
into brain "cat > start.sh" << 'START'
#!/bin/bash
# The connectors' addresses, asked for on every start. No keys anywhere.
gateway() { sprite-env connectors find "$1" | jq -r 'select(.match == "connected") | .connector.gateway_base_url'; }
export MODEL_URL="$(gateway openrouter)/api/v1" GITHUB_URL="$(gateway github)" BELL_HOST=0.0.0.0 WARD=http://theatre--ward.sprite.internal
exec python3 "$HOME/boltmedic/brain/agent.py"
START
into brain "sprite-env service register bell --port 8082 --protocol http --env REPO=$REPO -- bash \$HOME/start.sh" || true

api "service-grant create surgeon-to-theatre --scope org --service theatre --source-label brain --target-label ward" || true
api "service-grant create ward-to-bell --scope org --service bell --source-label ward --target-label brain" || true

# From here on the ward can't reach the internet. Strangers' code lives there.
api "sprite network-policy set ward --input-json '{\"rules\":[{\"domain\":\"*\",\"action\":\"deny\"}]}'"
api sprite update ward --public
api sprite get ward | grep '"url"'
