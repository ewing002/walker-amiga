# add SHIFT frames to every "--press F:..." / "--move F:..." argument (the first number of the spec)
{ for (i = 1; i <= NF; i++) if ($(i-1) == "--press" || $(i-1) == "--move") { n = index($i, ":"); $i = (substr($i, 1, n-1) + SHIFT) substr($i, n) } print }
