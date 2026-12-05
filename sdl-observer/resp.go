package main

import (
	"bufio"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"math"
	"strconv"
	"strings"
)

// SDLEventKind distinguishes SDL read and write operations.
type SDLEventKind string

const (
	EventSDLWrite SDLEventKind = "sdl_write"
	EventSDLRead  SDLEventKind = "sdl_read"
)

// ParsedCommand represents a single Redis command relevant to SDL auditing.
type ParsedCommand struct {
	Kind      SDLEventKind
	Namespace string
	Cell      string
	Value     *float64
}

// ParseSDLKey extracts (namespace, cell) from a Redis key.
// Supports ricsdl format "{namespace},load:<cell>" as well as "namespace::load:<cell>"
// and "namespace:load:<cell>".
func ParseSDLKey(key string) (namespace, field string, ok bool) {
	if strings.HasPrefix(key, "{") {
		if idx := strings.Index(key, "},"); idx > 1 {
			return key[1:idx], key[idx+2:], true
		}
	}
	if idx := strings.Index(key, "::"); idx > 0 {
		return key[:idx], key[idx+2:], true
	}
	if idx := strings.Index(key, ":"); idx > 0 {
		return key[:idx], key[idx+1:], true
	}
	return "", "", false
}

// ExtractCellFromField extracts the cell ID from a field named "load:<cell_id>".
func ExtractCellFromField(field string) (string, bool) {
	if !strings.HasPrefix(field, "load:") {
		return "", false
	}
	cell := strings.TrimPrefix(field, "load:")
	if cell == "" {
		return "", false
	}
	return cell, true
}

// DecodeFloatValue decodes a numeric load value from either plain UTF-8 text
// (e.g. "0.75") or MessagePack (float64, float32, int/uint, or str/bin holding a float).
func DecodeFloatValue(raw []byte) (float64, bool) {
	if len(raw) == 0 {
		return 0, false
	}
	// 1. Plain ASCII/UTF-8 string
	s := strings.TrimSpace(string(raw))
	if v, err := strconv.ParseFloat(s, 64); err == nil && !math.IsNaN(v) && !math.IsInf(v, 0) {
		return v, true
	}

	// 2. MessagePack formats used by ricsdl / msgpack-python
	b := raw[0]
	switch {
	case b == 0xca && len(raw) == 5: // float32
		bits := binary.BigEndian.Uint32(raw[1:5])
		v := float64(math.Float32frombits(bits))
		return v, !math.IsNaN(v) && !math.IsInf(v, 0)
	case b == 0xcb && len(raw) == 9: // float64
		bits := binary.BigEndian.Uint64(raw[1:9])
		v := math.Float64frombits(bits)
		return v, !math.IsNaN(v) && !math.IsInf(v, 0)
	case b <= 0x7f && len(raw) == 1: // positive fixint
		return float64(b), true
	case b >= 0xe0 && len(raw) == 1: // negative fixint
		return float64(int8(b)), true
	case b == 0xd0 && len(raw) == 2: // int8
		return float64(int8(raw[1])), true
	case b == 0xd1 && len(raw) == 3: // int16
		return float64(int16(binary.BigEndian.Uint16(raw[1:3]))), true
	case b == 0xd2 && len(raw) == 5: // int32
		return float64(int32(binary.BigEndian.Uint32(raw[1:5]))), true
	case b == 0xd3 && len(raw) == 9: // int64
		return float64(int64(binary.BigEndian.Uint64(raw[1:9]))), true
	case b >= 0xa0 && b <= 0xbf: // fixstr
		n := int(b & 0x1f)
		if len(raw) == 1+n {
			v, err := strconv.ParseFloat(strings.TrimSpace(string(raw[1:])), 64)
			return v, err == nil && !math.IsNaN(v) && !math.IsInf(v, 0)
		}
	case b == 0xd9 && len(raw) >= 2: // str 8
		n := int(raw[1])
		if len(raw) == 2+n {
			v, err := strconv.ParseFloat(strings.TrimSpace(string(raw[2:])), 64)
			return v, err == nil && !math.IsNaN(v) && !math.IsInf(v, 0)
		}
	}
	return 0, false
}

// ReadRESPCommand reads a single RESP2 array command from r and returns its
// raw wire bytes (to forward untouched) along with its parsed arguments.
func ReadRESPCommand(r *bufio.Reader) (wire []byte, args [][]byte, err error) {
	line, err := r.ReadBytes('\n')
	if err != nil {
		return nil, nil, err
	}
	wire = append(wire, line...)

	trimmed := strings.TrimRight(string(line), "\r\n")
	if len(trimmed) == 0 {
		return wire, nil, errors.New("empty RESP line")
	}

	// Inline command (non-array)
	if trimmed[0] != '*' {
		parts := strings.Fields(trimmed)
		args = make([][]byte, len(parts))
		for i, p := range parts {
			args[i] = []byte(p)
		}
		return wire, args, nil
	}

	count, err := strconv.Atoi(trimmed[1:])
	if err != nil || count < 0 {
		return wire, nil, fmt.Errorf("invalid RESP array count %q", trimmed)
	}
	args = make([][]byte, 0, count)
	for i := 0; i < count; i++ {
		hdr, err := r.ReadBytes('\n')
		if err != nil {
			return wire, nil, err
		}
		wire = append(wire, hdr...)
		ht := strings.TrimRight(string(hdr), "\r\n")
		if len(ht) == 0 || ht[0] != '$' {
			return wire, nil, fmt.Errorf("expected bulk string header, got %q", ht)
		}
		sz, err := strconv.Atoi(ht[1:])
		if err != nil || sz < 0 {
			return wire, nil, fmt.Errorf("invalid bulk string length %q", ht)
		}
		buf := make([]byte, sz+2) // payload + \r\n
		if _, err := io.ReadFull(r, buf); err != nil {
			return wire, nil, err
		}
		wire = append(wire, buf...)
		args = append(args, buf[:sz])
	}
	return wire, args, nil
}

// ExtractSDLEvents inspects a parsed Redis command and returns any matching
// SDL read/write observations for watched namespaces.
func ExtractSDLEvents(args [][]byte, watchedNamespaces map[string]bool) []ParsedCommand {
	if len(args) < 2 {
		return nil
	}
	cmd := strings.ToUpper(string(args[0]))
	var out []ParsedCommand

	addEvent := func(kind SDLEventKind, keyBytes []byte, valBytes []byte) {
		ns, field, ok := ParseSDLKey(string(keyBytes))
		if !ok || (len(watchedNamespaces) > 0 && !watchedNamespaces[ns]) {
			return
		}
		cell, ok := ExtractCellFromField(field)
		if !ok {
			return
		}
		ev := ParsedCommand{Kind: kind, Namespace: ns, Cell: cell}
		if kind == EventSDLWrite {
			v, ok := DecodeFloatValue(valBytes)
			if !ok {
				return
			}
			ev.Value = &v
		}
		out = append(out, ev)
	}

	switch cmd {
	case "SET":
		if len(args) >= 3 {
			addEvent(EventSDLWrite, args[1], args[2])
		}
	case "SETEX", "PSETEX":
		if len(args) >= 4 {
			addEvent(EventSDLWrite, args[1], args[3])
		}
	case "MSET":
		for i := 1; i+1 < len(args); i += 2 {
			addEvent(EventSDLWrite, args[i], args[i+1])
		}
	case "GET":
		addEvent(EventSDLRead, args[1], nil)
	case "MGET":
		for i := 1; i < len(args); i++ {
			addEvent(EventSDLRead, args[i], nil)
		}
	}
	return out
}
