// Who may drive the bridge. Browsers always send Origin on cross-origin fetch/POST and pages cannot forge it,
// so control requests from any page other than the site (or a local dev copy) are refused before they run.
// CORS headers alone only hide responses; this check is what stops the request.
internal static class BridgeRequestPolicy
{
    private static readonly HashSet<string> SiteOrigins = new(StringComparer.OrdinalIgnoreCase)
    {
        "https://itlubs.com",
        "https://www.itlubs.com",
    };

    // http://localhost[:port] or http://127.0.0.1[:port] serving web/ for local testing.
    private static bool IsLocalOrigin(string origin) =>
        Uri.TryCreate(origin, UriKind.Absolute, out var uri)
        && uri.Scheme == Uri.UriSchemeHttp
        && (uri.Host == "localhost" || uri.Host == "127.0.0.1")
        && uri.AbsolutePath == "/"
        && origin.TrimEnd('/') == uri.GetLeftPart(UriPartial.Authority);

    internal static bool IsAllowedOrigin(string? origin) =>
        !string.IsNullOrEmpty(origin) && (SiteOrigins.Contains(origin) || IsLocalOrigin(origin));

    internal static bool IsControlPath(string? path) => path is "/start" or "/stop";

    // Status code to refuse the request with, or null to handle it.
    // Any request carrying a foreign Origin is refused; /start and /stop also need POST and an allowed Origin.
    internal static int? Refusal(string method, string? path, string? origin)
    {
        if (!string.IsNullOrEmpty(origin) && !IsAllowedOrigin(origin)) return 403;
        if (method == "OPTIONS") return null;
        if (IsControlPath(path))
        {
            if (method != "POST") return 405;
            if (!IsAllowedOrigin(origin)) return 403;
        }
        return null;
    }
}
