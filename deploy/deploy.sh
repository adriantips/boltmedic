#!/bin/bash
# Puts the ward and the surgeon in two Sprites.   deploy.sh ORG [OWNER/REPO]
# First: an SSH key registered with Fly (KEY=path picks one), and an OpenRouter connector
# that Sprites labelled "brain" may use. For pull requests also a GitHub one.
# Run it again to update both. PAID=1 lets it spend 15 cents a day on a better model.
set -e
cd "$(dirname "$0")/.."
ORG=$1 REPO=$2
[ -n "$ORG" ] || { sed -n 2,5p "$0"; exit 1; }
SSH=(ssh -o BatchMode=yes ${KEY:+-i "$KEY" -o IdentitiesOnly=yes})
api()   { "${SSH[@]}" "$ORG@sprites.dev" "$@"; }
into()  { "${SSH[@]}" "$1--default--$ORG@sprites.dev" "$2"; }
quiet() { "$@" > /dev/null 2>&1; }
step()  { echo "- $*"; }

step "two Sprites"
for s in ward brain; do quiet api sprite get $s < /dev/null || api sprite create $s --label $s < /dev/null > /dev/null; done
quiet api sprite network-policy delete ward < /dev/null || true      # it needs its packages first

step "the code"
git archive HEAD | into ward 'rm -rf boltmedic && mkdir boltmedic && tar x -C boltmedic'
git archive HEAD brain | into brain 'rm -rf boltmedic && mkdir boltmedic && tar x -C boltmedic'

step "a compiler and QEMU for the ward, then build"
into ward 'sudo apt-get update -qq && sudo apt-get install -y -qq qemu-system-x86 clang lld llvm nasm python3 > /dev/null && cd boltmedic && ./build.sh' < /dev/null

step "services"
service() {       # service SPRITE NAME PORT [ENV and command]: replaces the one that was there
    quiet into "$1" "sprite-env service unregister $2" < /dev/null || true
    into "$1" "sprite-env service register $2 --port $3 --protocol http $4" < /dev/null > /dev/null
}
service ward http 8080 "--env THEATRE_HOST=0.0.0.0 --env STATE=\$HOME/state --env BELL=http://bell--brain.sprite.internal/ -- python3 \$HOME/boltmedic/ward/gateway.py"
service ward theatre 8081
into brain 'cat > start.sh' << 'START'
#!/bin/bash
# The connectors' addresses, asked for on every start. No keys anywhere.
gateway() { sprite-env connectors find "$1" | python3 -c 'import json, sys
found = json.load(sys.stdin)
if found.get("match") == "connected": print(found["connector"]["gateway_base_url"].rstrip("/"))'; }
MODEL=$(gateway openrouter)
[ -n "$MODEL" ] || { echo "no OpenRouter connector for this Sprite"; sleep 20; exit 1; }
export STATE="$HOME/state"       # what it spent and which PRs it opened outlive an update
export MODEL_URL="$MODEL/v1" GITHUB_URL="$(gateway github)" BELL_HOST=0.0.0.0 WARD=http://theatre--ward.sprite.internal
exec python3 "$HOME/boltmedic/brain/agent.py"
START
service brain bell 8082 "--env REPO=$REPO --env PAID=${PAID:-0} -- bash \$HOME/start.sh"

step "who may call whom"
grant() { quiet api service-grant get "$2" "$1" --scope org < /dev/null ||
          api "service-grant create $1 --scope org --service $2 --source-label $3 --target-label $4" < /dev/null > /dev/null; }
grant surgeon-to-theatre theatre brain ward
grant ward-to-bell bell ward brain

# From here on the ward can't reach the internet. Strangers' code lives there.
step "the ward goes offline"
api "sprite network-policy set ward --input-json '{\"rules\":[{\"domain\":\"*\",\"action\":\"deny\"}]}'" < /dev/null > /dev/null

step "and opens its door"
api sprite update ward --public < /dev/null > /dev/null
api sprite get ward < /dev/null | grep -o '"url": *"[^"]*"'
