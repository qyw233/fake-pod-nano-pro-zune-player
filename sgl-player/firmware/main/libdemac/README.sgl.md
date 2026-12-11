# Rockbox libdemac

The portable Monkey's Audio decoder comes from
[Rockbox eafcc2c9](https://github.com/Rockbox/rockbox/tree/eafcc2c9de0b6052df2b2a42e83fe42f0e3eaf9c/lib/rbcodec/codecs/demac)
and is licensed under GPL-2.0-or-later. See COPYING and the source notices.
SGL supplies its own file parsing and I/O. The port uses portable filter math,
bounds entropy input, and allocates filter history only while an APE is open.
The decoder keeps single-stream state and is owned by AudioTask.
