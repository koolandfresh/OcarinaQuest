package org.triaevum.android;

import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;

/** A single bounded Zstandard frame, read only by the setup worker. */
final class ShaderStream extends FilterInputStream {
    static { System.loadLibrary("oqseed"); }
    private static native long create() throws IOException;
    private static native long decode(long context, byte[] input, int from, int size,
                                      byte[] output, int offset, int capacity) throws IOException;
    private static native void destroy(long context);

    private final byte[] input = new byte[256 * 1024];
    private final byte[] single = new byte[1];
    private long context;
    private int pos, limit;
    private boolean done;

    ShaderStream(InputStream source) throws IOException {
        super(source);
        try {
            context = create();
        } catch (IOException e) {
            source.close();
            throw e;
        }
    }

    @Override public int read() throws IOException {
        return read(single, 0, 1) < 0 ? -1 : single[0] & 255;
    }

    @Override public int read(byte[] out, int offset, int count) throws IOException {
        if (context == 0) throw new IOException("Closed shader stream");
        if (offset < 0 || count < 0 || count > out.length - offset)
            throw new IndexOutOfBoundsException();
        if (count == 0) return 0;
        while (!done) {
            if (pos == limit) {
                pos = 0;
                // A decoder may still have output buffered after the last input.
                limit = Math.max(0, in.read(input));
            }
            long result = decode(context, input, pos, limit - pos, out, offset, count);
            pos += (int)((result >>> 32) & 0x7fffffff);
            int produced = (int)result;
            done = result < 0;
            if (done && (pos != limit || in.read() != -1))
                throw new IOException("Unexpected data after compressed shaders");
            if (produced != 0) return produced;
            if (result == 0) throw new IOException("Incomplete compressed shaders");
        }
        return -1;
    }

    @Override public boolean markSupported() { return false; }
    @Override public void reset() throws IOException { throw new IOException("Cannot rewind shaders"); }
    @Override public long skip(long n) throws IOException {
        byte[] buf = new byte[8192];
        long total = 0;
        while (total < n) {
            int got = read(buf, 0, (int)Math.min(n - total, buf.length));
            if (got < 0) break;
            total += got;
        }
        return total;
    }

    @Override public void close() throws IOException {
        if (context != 0) {
            destroy(context);
            context = 0;
            super.close();
        }
    }
}
