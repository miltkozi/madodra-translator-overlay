package dev.miltkozi.madodra;

import android.os.Bundle;

// Only prompt bytes cross the boundary. Paths, libraries and model are service-owned.
interface IPlamoInference {
    long beginRequest();
    Bundle infer(long requestId, boolean automatic, in byte[] prompt);
    oneway void cancel(long requestId);
    void unload();
}
