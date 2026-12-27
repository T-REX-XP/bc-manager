#!/bin/sh
# Read-only comparison against checksum-verified release expectations.
# Uses BB10's existing cksum and ls; never opens account data or key bodies.
normalized_links() {
    while IFS= read -r line || test -n "$line"; do
        case "$line" in ''|'#'*) continue;; esac
        echo "$line"
    done < "$1"
}
verify_package() {
    addon=$1
    shift
    if test ! -d "$addon"; then echo absent; return; fi
    for row do
        kind=${row%%:*}; rest=${row#*:}; file=${rest%%:*}; rest=${rest#*:}
        case "$kind" in
            a) if test -e "$file" -o -L "$file"; then echo different; return; fi ;;
            f|n)
                test -f "$file" || { echo different; return; }
                wanted=$rest
                if test "$kind" = f; then observed=$(cksum "$file") || return 1
                else
                    observed=$(normalized_links "$file" | cksum) || return 1
                fi
                set -- $observed
                test "$1:$2" = "$wanted" || { echo different; return; }
                ;;
            l)
                test -L "$file" || { echo different; return; }
                set -- $(ls -ldn "$file")
                test "${11-}" = "$rest" || { echo different; return; }
                ;;
            p|q)
                owner=${rest%%:*}; rest=${rest#*:}
                if test "$kind" = p; then group=${rest%%:*}; mode=${rest#*:}
                else
                    mode=${rest%%:*}; reference=${rest#*:}
                    test -d "$reference" -a ! -L "$reference" || { echo different; return; }
                    set -- $(ls -ldn "$reference")
                    group=$4
                    test "$group" -ge 10000 -a "$group" -lt 20000 || { echo different; return; }
                fi
                test ! -L "$file" || { echo different; return; }
                set -- $(ls -ldn "$file")
                test "$3:$4:${1#?}" = "$owner:$group:$mode" || { echo different; return; }
                ;;
            *) return 1 ;;
        esac
    done
    echo installed
}
verify_package "$@"
