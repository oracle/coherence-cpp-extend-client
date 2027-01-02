/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
import com.tangosol.io.AbstractEvolvable;
import com.tangosol.io.pof.EvolvablePortableObject;
import com.tangosol.io.pof.PofReader;
import com.tangosol.io.pof.PofWriter;

import java.io.IOException;

/** The installed C++ consumer knows only field 0 of this version 2 payload. */
public final class TopicPayload extends AbstractEvolvable implements EvolvablePortableObject {
    long id;
    String extra;

    public TopicPayload() {}

    TopicPayload(long id, String extra) {
        this.id = id;
        this.extra = extra;
    }

    public int getImplVersion() {
        return 2;
    }

    public void readExternal(PofReader in) throws IOException {
        id = in.readLong(0);
        extra = in.readString(1);
    }

    public void writeExternal(PofWriter out) throws IOException {
        out.writeLong(0, id);
        out.writeString(1, extra);
    }
}
