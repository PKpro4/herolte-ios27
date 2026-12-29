#!/bin/bash
# check-armv8.sh FILE...: fails if a Mach-O holds an instruction the Galaxy S7's cores (ARMv8.0) do not have: LSE atomics,
# pointer authentication, RCpc, dot product and the like. OBJDUMP: an llvm-objdump (default: Xcode's).
set -euo pipefail
OBJDUMP=${OBJDUMP:-xcrun llvm-objdump}
bad=0
for f in "$@"; do
	dis=$($OBJDUMP -d --no-show-raw-insn "$f")
	total=$(printf '%s\n' "$dis" | grep -cE '^[[:space:]]*[0-9a-f]+:[[:space:]]') || { echo "$f: no instructions read" >&2; exit 1; }
	hits=$(printf '%s\n' "$dis" | awk '
		$1 ~ /^[0-9a-f]+:$/ {
			m = $2
			if (m ~ /^(cas|casp)(a|l|al)?[bh]?(\.|$)/ || m ~ /^swp(a|l|al)?[bh]?$/ ||
			    m ~ /^(ld|st)(add|clr|eor|set|smax|smin|umax|umin)(a|l|al)?[bh]?$/ ||
			    m ~ /^(pac|aut|xpac)/ || m ~ /^(retaa|retab|braa|brab|braaz|brabz|blraa|blrab|blraaz|blrabz|eretaa|eretab|ldraa|ldrab)$/ ||
			    m ~ /^(ldapr|ldapur|stlur)/ || m ~ /^(sdot|udot|sqrdmlah|sqrdmlsh|fjcvtzs|fcmla|fcadd|fmlal|fmlsl)/ ||
			    m == "<unknown>")
				print
		}')
	# (paciasp and its like are hints, which an ARMv8.0 core passes over; a plain arm64 build has none all the same)
	if [ -n "$hits" ]; then
		echo "$f: NOT ARMv8.0:"; printf '%s\n' "$hits" | head -20; bad=1
	else
		echo "$f: $total instructions, none beyond ARMv8.0 found"
	fi
done
exit $bad
