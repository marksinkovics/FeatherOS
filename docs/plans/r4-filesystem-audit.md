# R4 audit: what `<filesystem>` and `<fstream>` need

Report only; nothing here is implemented. Checked against `src/libc/`, `src/libcxx/` and `docs/posix.md`.

`src/libcxx/` has no `<filesystem>` and no `<fstream>` (`ls src/libcxx`). The LLVM libc++ built for L1 (`tools/llvm/`) is a separate runtime; its `<filesystem>` is compiled out unless the libc calls below exist.

| Need | libc call | State |
| --- | --- | --- |
| `exists`, `status`, `file_size`, `last_write_time`, `is_*` | `stat`, `lstat`, `fstat` | exists |
| `directory_iterator` | `opendir`, `readdir`, `closedir`, `dirfd` | opendir, readdir, closedir exist; `dirfd` missing |
| `d_type` for iterator speed | `struct dirent::d_type` | `d_type` exists |
| `rename` | `rename` | exists |
| `remove` | `unlink`, `rmdir` | exists |
| `create_directory` | `mkdir` | exists |
| `create_directories` | `mkdir`, `stat` | exists |
| `canonical`, `weakly_canonical`, `absolute` | `realpath`, `getcwd` | exist |
| `current_path` | `getcwd`, `chdir` | exist |
| `read_symlink`, `create_symlink`, `create_hard_link` | `readlink`, `symlink`, `link` | exist; `link` gives `EPERM` on writable filesystems |
| `copy_file` | `open`, `read`, `write`, `fchmod` or `chmod` | open, read, write exist; `fchmod` missing, so copy permissions through `chmod(path)` |
| `permissions` | `chmod`, `fchmodat` | exist; `AT_SYMLINK_NOFOLLOW` gives `ENOTSUP` |
| `last_write_time(p, t)` | `utimensat`, `utimes` | missing (`utimensat`, `utimes`, `futimens` absent from the headers) |
| `resize_file` | `truncate`, `ftruncate` | `ftruncate` works on memory objects only; `truncate` missing from the headers |
| `space` | `statvfs` | exists (`sys/statvfs.h`) |
| `temp_directory_path` | `getenv("TMPDIR")`, `stat` | exists (`/tmp`) |
| `equivalent` | `stat` (`st_dev`, `st_ino`) | exists |
| `unique_path`, temp names | `mkstemp`, `mkdtemp` | exist (R4) |
| `<fstream>` | `fopen`, `fread`, `fwrite`, `fseek`, `ftell`, `fflush`, `fclose`; `open`/`fdopen` for libc++ `basic_filebuf` | stdio exists; libc++ filebuf also uses `fseeko`, `ftello` (missing) and `setvbuf` (exists) |
| thread-safe stdio | `flockfile`, `funlockfile` | exist |
| `std::error_code` messages | `strerror_r`, `errno` | exists |

Gaps to close first: `truncate`, `dirfd`, `fseeko`, `ftello`, a time setter (`utimensat`) and `fchmod` (needs a kernel change-by-handle call). All other rows were checked in `src/libc/include/`; `dirfd` is also absent from `dirent.h`.
