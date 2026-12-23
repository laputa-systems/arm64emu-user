# Print "binary::test<TAB>result" for each libtest log. A test's own output can
# separate its name from its result, which then stands alone on a later line. A
# test that re-executes its binary prints a whole nested report before that line;
# nested results are not the binary's own and are dropped. A test that started
# and never reported is "missing".
function flush_file(name) {
    if (pending[1] != "") result[pending[1]] = "missing"
    for (name in result) print binary "::" name "\t" result[name]
    split("", result)
    split("", pending)
    depth = 0
}
function report(value) {
    while (depth > 1 && pending[depth] == "") depth--
    if (depth == 1 && pending[1] != "") result[pending[1]] = value
    pending[depth] = ""
}
FNR == 1 {
    if (binary != "") flush_file()
    binary = FILENAME
    sub(/.*\//, "", binary)
    sub(/\.txt$/, "", binary)
}
/^running [0-9]+ tests?$/ { pending[++depth] = ""; next }
/^test result: / { if (depth > 1) depth--; next }
/^test .* \.\.\. / {
    name = $0
    sub(/^test /, "", name)
    sub(/ \.\.\. .*$/, "", name)
    if (depth == 1 && pending[1] != "") result[pending[1]] = "missing"
    pending[depth] = name
    rest = substr($0, length("test " name " ... ") + 1)
    sub(/^ignored, .*/, "ignored", rest)
    if (rest ~ /^(ok|FAILED|ignored)$/) report(rest)
    next
}
/^(ok|FAILED|ignored)$/ { report($0) }
END { if (binary != "") flush_file() }
