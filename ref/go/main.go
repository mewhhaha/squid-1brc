// Idiomatic multi-threaded Go reference implementation of 1BRC.
// Uses syscall.Mmap, goroutines, native Go maps (zero-alloc string(slice) lookup),
// bytes.IndexByte, fixed-point tenths, and slices.Sort.

package main

import (
	"bufio"
	"bytes"
	"fmt"
	"os"
	"runtime"
	"slices"
	"strconv"
	"sync"
	"syscall"
)

type stat struct {
	min   int32
	max   int32
	sum   int64
	count uint64
}

func parseTemp(data []byte, pos int) (int32, int) {
	n := len(data)
	neg := false
	if pos < n && data[pos] == '-' {
		neg = true
		pos++
	}
	var t int32
	if pos+2 < n && data[pos+1] == '.' {
		t = int32(data[pos]-'0')*10 + int32(data[pos+2]-'0')
		pos += 3
	} else if pos+3 < n && data[pos+2] == '.' {
		t = int32(data[pos]-'0')*100 + int32(data[pos+1]-'0')*10 + int32(data[pos+3]-'0')
		pos += 4
	} else {
		for pos < n && data[pos] != '\n' {
			if data[pos] >= '0' && data[pos] <= '9' {
				t = t*10 + int32(data[pos]-'0')
			}
			pos++
		}
	}
	if pos < n && data[pos] == '\r' {
		pos++
	}
	if pos < n && data[pos] == '\n' {
		pos++
	}
	if neg {
		return -t, pos
	}
	return t, pos
}

func processChunk(data []byte) map[string]*stat {
	m := make(map[string]*stat, 512)
	pos := 0
	n := len(data)
	for pos < n {
		semi := bytes.IndexByte(data[pos:], ';')
		if semi < 0 {
			break
		}
		name := data[pos : pos+semi]
		temp, next := parseTemp(data, pos+semi+1)
		if len(name) > 0 {
			if s, ok := m[string(name)]; ok {
				if temp < s.min {
					s.min = temp
				}
				if temp > s.max {
					s.max = temp
				}
				s.sum += int64(temp)
				s.count++
			} else {
				m[string(name)] = &stat{
					min:   temp,
					max:   temp,
					sum:   int64(temp),
					count: 1,
				}
			}
		}
		pos = next
	}
	return m
}

func roundMeanTenths(sum int64, count uint64) int32 {
	c := int64(count)
	num := sum*2 + c
	den := c * 2
	if num >= 0 {
		return int32(num / den)
	}
	return int32(-(((-num) + den - 1) / den))
}

func writeTenths(w *bufio.Writer, v int32) {
	if v < 0 {
		_ = w.WriteByte('-')
		v = -v
	}
	fmt.Fprintf(w, "%d.%d", v/10, v%10)
}

func defaultThreads() int {
	if env := os.Getenv("BRC_THREADS"); env != "" {
		if v, err := strconv.Atoi(env); err == nil && v >= 1 && v <= 256 {
			return v
		}
	}
	return runtime.NumCPU()
}

func main() {
	nthreads := defaultThreads()
	var path string
	for i := 1; i < len(os.Args); i++ {
		if (os.Args[i] == "-j" || os.Args[i] == "--threads") && i+1 < len(os.Args) {
			i++
			if v, err := strconv.Atoi(os.Args[i]); err == nil && v >= 1 && v <= 256 {
				nthreads = v
			}
		} else {
			path = os.Args[i]
		}
	}
	if path == "" {
		fmt.Fprintf(os.Stderr, "Usage: %s [-j THREADS] <measurements.txt>\n", os.Args[0])
		os.Exit(2)
	}

	f, err := os.Open(path)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	fi, err := f.Stat()
	if err != nil {
		f.Close()
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	size := int(fi.Size())
	if size == 0 {
		f.Close()
		fmt.Println("{}")
		return
	}

	data, err := syscall.Mmap(int(f.Fd()), 0, size, syscall.PROT_READ, syscall.MAP_PRIVATE)
	f.Close()
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	defer syscall.Munmap(data)

	if size < 1024*1024 {
		nthreads = 1
	}

	type span struct{ start, end int }
	var spans []span
	pos := 0
	for i := 0; i < nthreads && pos < size; i++ {
		end := (size * (i + 1)) / nthreads
		if end < size {
			nl := bytes.IndexByte(data[end:], '\n')
			if nl >= 0 {
				end = end + nl + 1
			} else {
				end = size
			}
		}
		spans = append(spans, span{pos, end})
		pos = end
	}

	results := make([]map[string]*stat, len(spans))
	var wg sync.WaitGroup
	for i, sp := range spans {
		wg.Add(1)
		go func(idx int, s span) {
			defer wg.Done()
			results[idx] = processChunk(data[s.start:s.end])
		}(i, sp)
	}
	wg.Wait()

	merged := results[0]
	for i := 1; i < len(results); i++ {
		for k, s := range results[i] {
			if dst, ok := merged[k]; ok {
				if s.min < dst.min {
					dst.min = s.min
				}
				if s.max > dst.max {
					dst.max = s.max
				}
				dst.sum += s.sum
				dst.count += s.count
			} else {
				merged[k] = s
			}
		}
	}

	names := make([]string, 0, len(merged))
	for k := range merged {
		names = append(names, k)
	}
	slices.Sort(names)

	w := bufio.NewWriterSize(os.Stdout, 65536)
	_ = w.WriteByte('{')
	for i, name := range names {
		if i > 0 {
			_, _ = w.WriteString(", ")
		}
		s := merged[name]
		_, _ = w.WriteString(name)
		_ = w.WriteByte('=')
		writeTenths(w, s.min)
		_ = w.WriteByte('/')
		writeTenths(w, roundMeanTenths(s.sum, s.count))
		_ = w.WriteByte('/')
		writeTenths(w, s.max)
	}
	_, _ = w.WriteString("}\n")
	_ = w.Flush()
}
