#!/bin/bash
# Compares the machine code of two checkouts, function by function: compare-machine-code.sh <old-checkout> <new-checkout>
# Linux, needs x86_64-w64-mingw32-gcc (apt: gcc-mingw-w64-x86-64). Prints the functions whose instructions differ.
# It leaves out names, so it doesn't see a call to another function or a changed string: read the source diff for those.
out=$(mktemp -d)
mkdir "$out/shaders"
for shader in $(grep -ho 'shaders/[A-Za-z]*\.h' "$1/src/D3D11Renderer.c" "$2/src/D3D11Renderer.c" | sort -u); do
    echo "static const unsigned char g_$(basename "$shader" .h)[1] = {0};" > "$out/$shader"
done

compile()
{
    cd "$1/src" || exit 1
    object="$2/$(basename "$3" .c)"
    if ! x86_64-w64-mingw32-gcc -std=c17 -O2 -w -DBUILD_DEBUG=1 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 \
        -DWINVER=0x0A00 -DAPP_VERSION='""' -DAPP_NAME='""' -DRENDER_PREFER_HIGH_PERFORMANCE_GPU=0 \
        -I. -I../ext -I"$(dirname "$2")" -c "$3" -o "$object.o" 2> "$object.log"; then
        echo "NOT COMPARED, doesn't compile: $3 in $1: $(grep -m1 error "$object.log")"
        return
    fi
    # One line per function: its name, then its instructions without addresses and symbol names.
    objdump -d --no-show-raw-insn "$object.o" | awk '
        /^[0-9a-f]+ <.*>:$/ { if (name) print name "\t" code; name = $2; gsub(/[<>:]/, "", name); code = ""; next }
        /^ *[0-9a-f]+:/ { sub(/^ *[0-9a-f]+:\t/, ""); sub(/ *#.*/, ""); sub(/<.*>/, "")
            if ($1 ~ /^(j|call)/ && $2 ~ /^[0-9a-f]+$/) $2 = ""
            if ($0 ~ /\(%rip\)/) sub(/-?0x[0-9a-f]+\(%rip\)/, "(%rip)")
            if ($1 !~ /^(nop|xchg|data16|cs)/) code = code $0 ";" }
        END { if (name) print name "\t" code }' > "$object.functions"
}
export -f compile

# Win32File.c and S3Seed.c are included by other files.
for side in 1 2; do
    mkdir "$out/$side"
    tree=$(realpath "${!side}")
    (cd "$tree/src" && ls ./*.c tests/TestMain.c | grep -vE "Win32File|S3Seed") | xargs -P 4 -I{} bash -c "compile '$tree' '$out/$side' {}"
done

for new in "$out"/2/*.functions; do
    file=$(basename "$new" .functions)
    if [ ! -f "$out/1/$file.functions" ]; then
        echo "$file: only in the new checkout"
        continue
    fi
    # A renamed function has the same instructions under another name: only code without a match in the old file is printed.
    awk -F'\t' -v file="$file" 'NR == FNR { count[$2]++; next } count[$2]-- <= 0 { print file ": " $1 }' "$out/1/$file.functions" "$new"
done
echo "$(cat "$out"/2/*.functions | wc -l) functions compared"
rm -r "$out"
