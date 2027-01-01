/* Copyright (c) 2027, Oracle and/or its affiliates. UPL 1.0 https://oss.oracle.com/licenses/upl. */
package tracing;
import com.tangosol.io.pof.*;
import com.tangosol.util.InvocableMap;
import java.io.IOException;
public class TraceTestProcessor implements InvocableMap.EntryProcessor, PortableObject {
    private int delay;
    public Object process(InvocableMap.Entry entry) {
        if (delay == 0) throw new IllegalStateException("expected trace test error");
        try { Thread.sleep(delay); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
        return entry.getValue();
    }
    public void readExternal(PofReader in) throws IOException { delay = in.readInt(0); }
    public void writeExternal(PofWriter out) throws IOException { out.writeInt(0, delay); }
}
