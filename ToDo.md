
- [ ] Remove the data-first/data-link distinction, use only one link rather than a pair (means no editing, only overwriting)
- [ ] Add 'stale' state to free list to prevent crash leaks
- [ ] Look into corruption recovery schemes:
    - Better corruption reporting during read/write
    - Try older links?
    - Replace CRC32 with Reed-Solomon?

