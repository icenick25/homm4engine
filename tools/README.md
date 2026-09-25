# Tools

The earlier research workspace contains independently authored PowerShell tools for
the observed H4R v5 format. They should be migrated here only after adding a license
header, synthetic fixtures, and automated tests. Until then, this directory records
the required interfaces:

- `h4r list ARCHIVE`
- `h4r extract ARCHIVE OUTPUT`
- `h4r pack INPUT OUTPUT`
- strict bounds checking and path traversal rejection
- preservation of entry order, timestamps, flags, and unknown metadata
