"""Small, dependency-free bindings for the stable libclang C indexing API."""
import ctypes as C
from ctypes.util import find_library
from functools import lru_cache
import os
from pathlib import Path

Ptr, UInt, Text = C.c_void_p, C.c_uint, C.c_char_p


class String(C.Structure):
    _fields_ = [("data", Ptr), ("flags", UInt)]


class Location(C.Structure):
    _fields_ = [("ptr", Ptr * 2), ("data", UInt)]


class Range(C.Structure):
    _fields_ = [("ptr", Ptr * 2), ("begin", UInt), ("end", UInt)]


class Cursor(C.Structure):
    _fields_ = [("kind", C.c_int), ("xdata", C.c_int), ("data", Ptr * 3)]

    @property
    def name(self):
        return decode(spelling(self))

    @property
    def site(self):
        return position(location(self))

    @property
    def last_line(self):
        return position(range_end(extent(self)))[1]

    def children(self):
        children = []

        @Visitor
        def collect(cursor, _parent, _data):
            children.append(cursor)
            return 1  # CXChildVisit_Continue

        visit(self, collect, None)
        return children


def library():
    if os.getenv("LIBCLANG"):
        return C.CDLL(os.environ["LIBCLANG"])
    for name in ["clang"] + [f"clang-{v}" for v in range(24, 12, -1)]:
        path = find_library(name)
        if path:
            return C.CDLL(path)
    raise SystemExit("Set LIBCLANG to the path of libclang.so (tested with LLVM 14).")


lib = library()
Visitor = C.CFUNCTYPE(UInt, Cursor, Cursor, Ptr)


def bind(name, result, *args):
    fn = getattr(lib, "clang_" + name)
    fn.restype, fn.argtypes = result, args
    return fn


cstring = bind("getCString", Text, String)
dispose = bind("disposeString", None, String)
new_index = bind("createIndex", Ptr, C.c_int, C.c_int)
drop_index = bind("disposeIndex", None, Ptr)
parse = bind("parseTranslationUnit", Ptr, Ptr, Text, C.POINTER(Text), C.c_int, Ptr, UInt, UInt)
drop_unit = bind("disposeTranslationUnit", None, Ptr)
root = bind("getTranslationUnitCursor", Cursor, Ptr)
visit = bind("visitChildren", UInt, Cursor, Visitor, Ptr)
spelling = bind("getCursorSpelling", String, Cursor)
location = bind("getCursorLocation", Location, Cursor)
extent = bind("getCursorExtent", Range, Cursor)
range_end = bind("getRangeEnd", Location, Range)
expansion = bind("getExpansionLocation", None, Location, C.POINTER(Ptr),
                 C.POINTER(UInt), C.POINTER(UInt), C.POINTER(UInt))
filename = bind("getFileName", String, Ptr)
included = bind("getIncludedFile", Ptr, Cursor)
referenced = bind("getCursorReferenced", Cursor, Cursor)
definition = bind("isCursorDefinition", UInt, Cursor)
linkage = bind("getCursorLinkage", C.c_int, Cursor)
count_diags = bind("getNumDiagnostics", UInt, Ptr)
diagnostic = bind("getDiagnostic", Ptr, Ptr, UInt)
severity = bind("getDiagnosticSeverity", UInt, Ptr)
diag_location = bind("getDiagnosticLocation", Location, Ptr)
drop_diag = bind("disposeDiagnostic", None, Ptr)


def decode(value):
    try:
        return (cstring(value) or b"").decode("utf-8")
    finally:
        dispose(value)


@lru_cache(None)
def file_path(handle):
    return Path(decode(filename(handle))) if handle else None


def position(loc):
    file, line, col = Ptr(), UInt(), UInt()
    expansion(loc, C.byref(file), C.byref(line), C.byref(col), None)
    return file_path(file.value), line.value, col.value


def walk(source, flags, consume):
    """Cursors and file handles never escape their owning translation unit."""
    args = (Text * len(flags))(*(os.fsencode(arg) for arg in flags))
    index = new_index(0, 0)
    unit = None
    try:
        # CXTranslationUnit_DetailedPreprocessingRecord retains includes and macro uses.
        unit = parse(index, os.fsencode(source), args, len(args), None, 0, 1)
        if not unit:
            raise RuntimeError(f"libclang could not parse {source.name}")
        for i in range(count_diags(unit)):
            diag = diagnostic(unit, i)
            try:
                if severity(diag) >= 3:
                    path, line, col = position(diag_location(diag))
                    # Compiler messages can echo credentials or source snippets.
                    name = path.name if path else source.name
                    raise RuntimeError(f"Clang error at {name}:{line}:{col} parsing {source.name}")
            finally:
                drop_diag(diag)
        consume(root(unit).children())
    finally:
        file_path.cache_clear()
        if unit:
            drop_unit(unit)
        drop_index(index)
