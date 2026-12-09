package main

import (
	"fmt"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"

	apfs "github.com/blacktop/go-apfs"
	"github.com/blacktop/go-apfs/types"

	"idroid/tools/fwprep/aea"
)

// openImage opens an APFS image: a plain one, or an AEA archive of one (decrypted as it is
// read, with the key from Apple's key server; keyFile, where given, holds the PEM key).
func openImage(path string) (*apfs.Reader, io.Closer, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, nil, err
	}
	info, err := f.Stat()
	if err != nil {
		f.Close()
		return nil, nil, err
	}
	var source io.ReaderAt = f
	size := info.Size()
	magic := make([]byte, 4)
	if _, err := f.ReadAt(magic, 0); err == nil && string(magic) == "AEA1" {
		key, err := archiveKey(f, size)
		if err != nil {
			f.Close()
			return nil, nil, err
		}
		r, err := aea.NewReader(f, size, key)
		if err != nil {
			f.Close()
			return nil, nil, fmt.Errorf("%s: %w", path, err)
		}
		source, size = r, r.Size()
	}
	r, err := apfs.OpenReader(source, size)
	if err != nil {
		f.Close()
		return nil, nil, fmt.Errorf("%s: %w", path, err)
	}
	return r, f, nil
}

// archiveKey is the symmetric key of an AEA archive: unwrapped with the private key that
// Apple's key server publishes at the URL in the archive's metadata.
func archiveKey(f io.ReaderAt, size int64) ([]byte, error) {
	md, err := aea.ReadMetadata(f, size)
	if err != nil {
		return nil, err
	}
	return md.SymmetricKey(nil)
}

func ls(args []string) error {
	if len(args) < 1 {
		usage()
	}
	r, c, err := openImage(args[0])
	if err != nil {
		return err
	}
	defer c.Close()
	path := ""
	if len(args) > 1 {
		path = args[1]
	}
	dir, err := r.Lookup(path)
	if err != nil {
		return err
	}
	entries, err := r.ReadDirID(dir.ID)
	if err != nil {
		return err
	}
	for _, e := range entries {
		f, err := r.OpenFileID(e.ID)
		if err != nil {
			fmt.Printf("?          %12s %s (%v)\n", "", e.Name, err)
			continue
		}
		fmt.Printf("%-11v %12d %s\n", f.Mode, f.Size, e.Name)
	}
	return nil
}

// Extraction ----------------------------------------------------------------------------

type extractor struct {
	r     *apfs.Reader
	links map[uint64]string // a file's first path, for its other names (hard links)
	skip  func(rel string) bool
	files atomic.Int64
	bytes atomic.Int64
	buf   []byte
}

// extract copies the tree under `from` (a path in the image) into dest, with the files'
// permission bits, symbolic links and hard links. skip leaves out paths (relative to
// `from`) it is true for.
func extract(r *apfs.Reader, from, dest string, skip func(string) bool, progress func(files, bytes int64)) error {
	e := &extractor{r: r, links: map[uint64]string{}, skip: skip, buf: make([]byte, 1<<20)}
	top, err := r.Lookup(from)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(dest, 0o755); err != nil {
		return err
	}
	done := make(chan struct{})
	if progress != nil {
		go func() {
			for {
				select {
				case <-done:
					return
				case <-tick():
					progress(e.files.Load(), e.bytes.Load())
				}
			}
		}()
	}
	err = e.dir(top.ID, dest, "")
	close(done)
	if progress != nil {
		progress(e.files.Load(), e.bytes.Load())
	}
	return err
}

func (e *extractor) dir(id uint64, dest, rel string) error {
	entries, err := e.r.ReadDirID(id)
	if err != nil {
		return fmt.Errorf("%s: %w", rel, err)
	}
	for _, ent := range entries {
		childRel := ent.Name
		if rel != "" {
			childRel = rel + "/" + ent.Name
		}
		if e.skip != nil && e.skip(childRel) {
			continue
		}
		if strings.ContainsAny(ent.Name, "/\x00") || ent.Name == "." || ent.Name == ".." {
			return fmt.Errorf("unsafe name %q in %s", ent.Name, rel)
		}
		path := filepath.Join(dest, ent.Name)
		switch ent.Type {
		case uint16(types.DT_DIR):
			f, err := e.r.OpenFileID(ent.ID)
			if err != nil {
				return fmt.Errorf("%s: %w", childRel, err)
			}
			if err := os.Mkdir(path, 0o755); err != nil && !os.IsExist(err) {
				return err
			}
			if err := e.dir(ent.ID, path, childRel); err != nil {
				return err
			}
			// After its contents: a directory without write permission is still filled.
			if err := os.Chmod(path, unixMode(f.Mode)|0o700); err != nil {
				return err
			}
		case uint16(types.DT_LNK):
			target, err := e.r.Readlink(ent.ID)
			if err != nil {
				return fmt.Errorf("%s: %w", childRel, err)
			}
			os.Remove(path)
			if err := os.Symlink(target, path); err != nil {
				return err
			}
		case uint16(types.DT_REG):
			if first, ok := e.links[ent.ID]; ok {
				os.Remove(path)
				// An app may not make hard links on Android (SELinux): a copy, there.
				if err := os.Link(first, path); err != nil {
					if err := copyFile(first, path); err != nil {
						return err
					}
				}
				continue
			}
			if err := e.file(ent.ID, path, childRel); err != nil {
				return err
			}
		default:
			// Devices, sockets, pipes: none belong in a root that is a host directory.
		}
	}
	return nil
}

func (e *extractor) file(id uint64, path, rel string) error {
	f, err := e.r.OpenFileID(id)
	if err != nil {
		return fmt.Errorf("%s: %w", rel, err)
	}
	out, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o600)
	if err != nil {
		return err
	}
	for off := int64(0); off < f.Size; {
		n := min(int64(len(e.buf)), f.Size-off)
		if _, err := f.ReadAt(e.buf[:n], off); err != nil && err != io.EOF {
			out.Close()
			return fmt.Errorf("%s: %w", rel, err)
		}
		if _, err := out.Write(e.buf[:n]); err != nil {
			out.Close()
			return err
		}
		off += n
		e.bytes.Add(n)
	}
	if err := out.Close(); err != nil {
		return err
	}
	if err := os.Chmod(path, unixMode(f.Mode)|0o600); err != nil {
		return err
	}
	e.links[id] = path
	e.files.Add(1)
	return nil
}

// unixMode keeps the permission bits; set-id bits mean nothing to the host's file system.
func unixMode(m fs.FileMode) fs.FileMode {
	return m.Perm() | (m & fs.ModeSticky)
}

func extractCmd(args []string) error {
	if len(args) < 2 {
		usage()
	}
	r, c, err := openImage(args[0])
	if err != nil {
		return err
	}
	defer c.Close()
	from := ""
	if len(args) > 2 {
		from = args[2]
	}
	return extract(r, from, args[1], nil, func(files, bytes int64) {
		fmt.Printf("progress %d files %d bytes\n", files, bytes)
	})
}

func decryptCmd(args []string) error {
	if len(args) != 2 {
		usage()
	}
	f, err := os.Open(args[0])
	if err != nil {
		return err
	}
	info, err := f.Stat()
	if err != nil {
		return err
	}
	key, err := archiveKey(f, info.Size())
	f.Close()
	if err != nil {
		return err
	}
	return aea.Decrypt(args[0], args[1], key)
}

func copyFile(from, to string) error {
	in, err := os.Open(from)
	if err != nil {
		return err
	}
	defer in.Close()
	info, err := in.Stat()
	if err != nil {
		return err
	}
	out, err := os.OpenFile(to, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, info.Mode().Perm()|0o600)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		out.Close()
		return err
	}
	if err := out.Close(); err != nil {
		return err
	}
	return os.Chmod(to, info.Mode().Perm())
}
