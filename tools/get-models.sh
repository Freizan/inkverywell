#!/bin/sh
# Downloads Quill's language models (SmolLM2 Instruct and Qwen2.5 Coder
# Instruct, Q4_0 GGUF from bartowski on Hugging Face) into downloads/models
# and checks them. With
# --push it also copies them over SSH to the running Kindle, where Quill
# looks for them.
set -e
cd "$(dirname "$0")/.."
M=downloads/models
mkdir -p $M
HF=https://huggingface.co/bartowski
sha256_ok() { # file expected
    if command -v sha256sum >/dev/null 2>&1; then
        printf '%s  %s\n' "$2" "$1" | sha256sum -c >/dev/null 2>&1
    else
        printf '%s  %s\n' "$2" "$1" | shasum -a 256 -c >/dev/null 2>&1
    fi
}
get() { # repo file sha256 target
    # Downloaded under .part and renamed when complete, so a stopped download
    # is carried on next time instead of being taken for the whole file.
    if [ -s "$M/$2" ] && ! sha256_ok "$M/$2" "$3"; then
        echo "Checksum mismatch for $M/$2, removing it" >&2
        rm -f "$M/$2"
    fi
    for attempt in 1 2; do
        if [ ! -s "$M/$2" ]; then
            curl -fL --retry 3 -C - -o "$M/$2.part" "$HF/$1/resolve/main/$2" || continue
            mv "$M/$2.part" "$M/$2"
        fi
        if sha256_ok "$M/$2" "$3"; then
            if [ "$PUSH" = 1 ]; then tools/push.sh "$M/$2:/mnt/us/linux/models/$4:644"; fi
            return 0
        fi
        echo "Checksum mismatch for $M/$2 (attempt $attempt), removing it" >&2
        rm -f "$M/$2"
    done
    echo "Could not fetch $M/$2 with a valid checksum" >&2
    exit 1
}
PUSH=0
if [ "$1" = --push ]; then PUSH=1; ./ssh.sh 'mkdir -p /mnt/us/linux/models'; fi
get SmolLM2-135M-Instruct-GGUF SmolLM2-135M-Instruct-Q4_0.gguf bcc3af2849ad6095af57e9b5cd43775256efdc66e306acb529172f92d0c04b03 smollm2-135m-q4_0.gguf
# QUICK_ONLY=1 stops at the quick model, the only one the release ships.
[ "$QUICK_ONLY" = 1 ] && exit 0
get SmolLM2-360M-Instruct-GGUF SmolLM2-360M-Instruct-Q4_0.gguf c3608933eb6e5763b87f769bda40c204dc158333668c7af214644fe39da58627 smollm2-360m-q4_0.gguf
get Qwen2.5-Coder-0.5B-Instruct-GGUF Qwen2.5-Coder-0.5B-Instruct-Q4_0.gguf bf52e650e19a33d965431b9b13d1ec2422c2a2be12274eaef1f15f3d5a330c6c qwen2.5-coder-0.5b-q4_0.gguf
