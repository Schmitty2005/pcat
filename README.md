# PCAT #

## CAT for Pascal Code ##

`pcat -n code.pas` will output code.pas in the console with colors.

`$ pcat --help
Usage: pcat [OPTION]... [FILE]...
Concatenate FILE(s) to standard output, with syntax colors for Pascal and
Markdown. With no FILE, or when FILE is -, read standard input.

  -n, --number            number all output lines
  -b, --number-nonblank   number non-empty output lines
  -l, --lang=LANG         force language: pascal, markdown, none, auto
  -p                      same as --lang=pascal
  -m                      same as --lang=markdown
  -r                      same as --lang=none (raw, no highlighting)
  -c, --color[=WHEN]      WHEN is always, never or auto (default: auto)
  -h, --help              display this help and exit
      --version           output version information and exit

Auto-detection by extension:
  Pascal:   .pas .pp .inc .lpr .dpr .p
  Markdown: .md .markdown .mdown .mkd
Colors are disabled automatically when stdout is not a terminal or when
the NO_COLOR environment variable is set.
`


