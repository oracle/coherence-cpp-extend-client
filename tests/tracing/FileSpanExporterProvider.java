/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
package tracing;

import io.opentelemetry.sdk.autoconfigure.spi.ConfigProperties;
import io.opentelemetry.sdk.autoconfigure.spi.traces.ConfigurableSpanExporterProvider;
import io.opentelemetry.sdk.common.CompletableResultCode;
import io.opentelemetry.sdk.trace.data.SpanData;
import io.opentelemetry.sdk.trace.export.SpanExporter;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.Collection;

public class FileSpanExporterProvider implements ConfigurableSpanExporterProvider {
    public String getName() { return "cpp-test"; }
    public SpanExporter createExporter(ConfigProperties config) {
        return new SpanExporter() {
            public synchronized CompletableResultCode export(Collection<SpanData> spans) {
                try {
                    StringBuilder text = new StringBuilder();
                    for (SpanData span : spans) {
                        text.append("{\"trace\":\"").append(span.getTraceId())
                            .append("\",\"span\":\"").append(span.getSpanId())
                            .append("\",\"parent\":\"").append(span.getParentSpanId())
                            .append("\",\"name\":\"").append(escape(span.getName()))
                            .append("\",\"status\":\"").append(span.getStatus().getStatusCode())
                            .append("\"}\n");
                    }
                    Files.write(Paths.get(System.getProperty("test.traces")),
                        text.toString().getBytes(StandardCharsets.UTF_8),
                        StandardOpenOption.CREATE, StandardOpenOption.APPEND);
                    return CompletableResultCode.ofSuccess();
                } catch (Exception error) {
                    error.printStackTrace();
                    return CompletableResultCode.ofFailure();
                }
            }
            public CompletableResultCode flush() { return CompletableResultCode.ofSuccess(); }
            public CompletableResultCode shutdown() { return CompletableResultCode.ofSuccess(); }
        };
    }
    private static String escape(String value) {
        return value.replace("\\", "\\\\").replace("\"", "\\\"")
            .replace("\n", "\\n").replace("\r", "\\r");
    }
}
