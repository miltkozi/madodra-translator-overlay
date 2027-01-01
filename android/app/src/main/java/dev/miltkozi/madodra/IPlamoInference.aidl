package dev.miltkozi.madodra;

import android.os.Bundle;

// Paths, libraries and model are service-owned.
interface IPlamoInference {
    long beginRequest();
    Bundle infer(long requestId, boolean automatic, in byte[] prompt, int maxTokens);
    oneway void cancel(long requestId);
    void unload();
}
