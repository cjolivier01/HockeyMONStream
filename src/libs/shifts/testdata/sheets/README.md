# Sheets a spreadsheet program saved

`shift_sheet_saved_test` (`../../ShiftSheetSavedTest.cpp`) reads these files. `written.csv` is the sheet the
library writes for the test's made-up list, and the test holds it to that byte for byte. Every file named
`libreoffice-…` is what LibreOffice Calc 24.2.7.2 (Ubuntu 24.04, run headless with `soffice --convert-to`) made
of it. They are kept as that program wrote them: do not edit one. `.gitattributes` here keeps git from
changing a line end in them.

| File | How it was made |
| --- | --- |
| `written.csv` | `shift_sheet_saved_test --written` |
| `libreoffice-ods.csv` | `written.csv` opened with the import's defaults, saved as `.ods`, that saved as CSV with the export's defaults |
| `libreoffice-xlsx.csv` | the same through `.xlsx`; the two are one file |
| `libreoffice-quoted.csv` | the `.ods` saved as CSV with **Quote all text cells** |
| `libreoffice-bom.csv` | the `.ods` saved as CSV with a byte order mark |
| `libreoffice-semicolons.csv` | the `.ods` saved as CSV with `;` as the field separator |
| `libreoffice-tabs.csv` | the `.ods` saved as CSV with a tab as the field separator |
| `libreoffice-utf16.csv` | the `.ods` saved as CSV in UTF-16 |
| `libreoffice-detected.csv` | `written.csv` opened with **Detect special numbers** under English (USA), saved as `.ods`, that saved as CSV |
| `typed.csv` | `written.csv` with five changes as a person types them: the start of row 2 as `0:00:08`, the end of row 3 as `50`, row 4 given to `home:17`, row 6 deleted, a row added for `home:07` from `0:00:41` to `0:00:55` |
| `libreoffice-typed-en-us.csv` | `typed.csv` opened with **Detect special numbers** under English (USA), saved as `.ods`, that saved as CSV |
| `libreoffice-typed-en-gb.csv` | the same under English (UK) |
| `typed-minutes.csv` | `written.csv` with the end of row 3 typed as `0:50`, fifty seconds |
| `libreoffice-typed-minutes-en-us.csv` | `typed-minutes.csv` opened with **Detect special numbers** under English (USA), saved as `.ods`, that saved as CSV |
| `libreoffice-typed-minutes-en-gb.csv` | the same under English (UK) |

**Detect special numbers** is how the files with typed cells were made without a person at a keyboard: with it
the import reads every cell the way Calc reads what is typed into one, so a time becomes a time of day. Without
it, which is the import's default, a time stays text and only a plain number is read as one: `07` comes back
as `7` in every file here.

The filter options, for `soffice --headless --convert-to`, with `F` for `Text - txt - csv (StarCalc)`:

| What | Option |
| --- | --- |
| to `.ods` or `.xlsx` with the defaults | `--convert-to ods` |
| to CSV with the defaults | `--convert-to csv` |
| quote all text cells | `--convert-to 'csv:F:44,34,76,1,,0,true'` |
| byte order mark | `--convert-to 'csv:F:44,34,76,1,,0,false,true,false,false,false,0,false,true'` |
| semicolons, tabs | `--convert-to 'csv:F:59,34,76,1'`, `--convert-to 'csv:F:9,34,76,1'` |
| UTF-16 | `--convert-to 'csv:F:44,34,65535,1'` |
| detect special numbers, English (USA) | `--infilter='F:44,34,76,1,,1033,false,true'` to `.ods`, then `--convert-to 'csv:F:44,34,76,1,,1033,false,true'` |
| detect special numbers, English (UK) | the same with `2057` for `1033` |

What the files show, and what `docs/shift-videos.md` says of a sheet because of it:

- Through its own formats Calc pads every row to the widest, so the first line comes back one cell longer, and
  a number loses a zero it began with.
- The sheet's first line survives because each of its cells is `NAME=VALUE`: a hash or a revision alone in a
  cell is a number to a spreadsheet, and a long one comes back in scientific notation.
- A whole number of seconds survives everything. A time with colons that is typed becomes a time of day:
  `0:00:08` is saved as `12:00:08 AM` under English (USA) and as `00:00:08` under English (UK), and both are
  read as eight seconds.
- `0:50`, typed for fifty seconds, becomes fifty minutes: `12:50:00 AM` or `00:50:00`. The sheet says fifty
  minutes from then on and is read as it stands, with a note that names the line and the other reading.
- A sheet saved with semicolons or tabs, or as UTF-16, is refused by what it is.
