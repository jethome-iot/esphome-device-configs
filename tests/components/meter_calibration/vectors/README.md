# meter.cal vectors

Copied byte for byte from jethome-iot/jeefs, `test-vectors/metercal/`, at commit
`96fc967d7165df4c3d1dfa585726b893409d4392`, the head of the pull request that defines format
version 1. `SHA256SUMS` lists the files as copied.

- `cases.json`: one case per outcome of the read procedure, with the outcome expected for a
  reader built for `reader_board_model`.
- `images/<case>.bin`: the 8192-byte EEPROM image of each case.
- `files/`: the `meter.cal` contents the images carry.

Refresh them from a newer jeefs commit by copying the three again and rewriting `SHA256SUMS`
(`shasum -a 256` over `cases.json`, `files/*` and `images/*`). The pre-commit hooks leave this
directory alone, so the files stay as jeefs wrote them.
