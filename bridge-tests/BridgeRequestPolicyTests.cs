using Xunit;

public class BridgeRequestPolicyTests
{
    [Theory]
    [InlineData("https://itlubs.com")]
    [InlineData("https://www.itlubs.com")]
    [InlineData("http://localhost:8080")]
    [InlineData("http://127.0.0.1:5500")]
    public void SiteAndLocalOriginsMayStartAndStop(string origin)
    {
        Assert.Null(BridgeRequestPolicy.Refusal("POST", "/start", origin));
        Assert.Null(BridgeRequestPolicy.Refusal("POST", "/stop", origin));
        Assert.Null(BridgeRequestPolicy.Refusal("GET", "/status", origin));
    }

    [Theory]
    [InlineData("https://evil.example")]
    [InlineData("https://itlubs.com.evil.example")]
    [InlineData("http://itlubs.com")]
    [InlineData("https://localhost")]
    [InlineData("http://localhost.evil.example")]
    [InlineData("null")]
    public void ForeignOriginsAreRefusedEverywhere(string origin)
    {
        foreach (var (method, path) in new[] { ("POST", "/start"), ("POST", "/stop"), ("GET", "/status"), ("GET", "/health"), ("OPTIONS", "/start") })
            Assert.Equal(403, BridgeRequestPolicy.Refusal(method, path, origin));
    }

    [Fact]
    public void ControlNeedsPost()
    {
        Assert.Equal(405, BridgeRequestPolicy.Refusal("GET", "/start", "https://itlubs.com"));
        Assert.Equal(405, BridgeRequestPolicy.Refusal("GET", "/stop", null));
    }

    [Fact]
    public void ControlWithoutOriginIsRefused()
    {
        Assert.Equal(403, BridgeRequestPolicy.Refusal("POST", "/start", null));
        Assert.Equal(403, BridgeRequestPolicy.Refusal("POST", "/stop", ""));
    }

    [Fact]
    public void ReadOnlyEndpointsWithoutOriginStayOpen()
    {
        Assert.Null(BridgeRequestPolicy.Refusal("GET", "/health", null));
        Assert.Null(BridgeRequestPolicy.Refusal("GET", "/status", null));
    }

    [Fact]
    public void PreflightFromSiteIsAnswered() =>
        Assert.Null(BridgeRequestPolicy.Refusal("OPTIONS", "/start", "https://itlubs.com"));
}
