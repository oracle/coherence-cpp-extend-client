/*
 * Copyright (c) 2027, Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_OPEN_TELEMETRY_HPP
#define COH_OPEN_TELEMETRY_HPP
#include "coherence/util/tracing/Tracing.hpp"
COH_OPEN_NAMESPACE3(coherence,util,tracing)
/** Install the adapter using the application's global OpenTelemetry provider.
 * Does not create a provider, exporter, or root span. Uses W3C trace context,
 * matching Java Extend. Baggage is deliberately not transmitted.
 */
void installOpenTelemetry();
COH_CLOSE_NAMESPACE3
#endif
