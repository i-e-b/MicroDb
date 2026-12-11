
## Improvements / fixes

- [ ] Scramble key values to better distribute in B-tree?
- [ ] Try using hash-function to map across multiple B-trees?
- [ ] Add 'stale' state to free list to prevent crash leaks
- [ ] Remove all `while (true)` like loops, and put safety limits on them

## Major changes

- [ ] In free-list and index, change from per-page CRC32 to per data item Reed-Solomon (see https://github.com/i-e-b/MultiCode/blob/main/c99/MultiCode.c )
- [ ] Remove the data-first/data-link distinction, use only one link rather than a pair (means no editing, only overwriting)
- [ ] Look into corruption recovery schemes:
    - Better corruption reporting during read/write
    - Try older links?
    - Replace CRC32 with Reed-Solomon?

