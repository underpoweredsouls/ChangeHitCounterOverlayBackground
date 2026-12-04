param (
    [string]$SourceName = "What your Overlay.html OBS Browser Source is called inside OBS",
    [string]$HostUri = "format: ws://localhost:port . usually: ws://127.0.0.1:4455",
    [string]$Password = "a5biEsf97XKQPOGV"
)                                                                 

#Full example:

#param (
#    [string]$SourceName = "hitOverlay",
#    [string]$HostUri = "ws://127.0.0.1:4455",
#    [string]$Password = "a5biEsf97XKQPOGV"
#)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Get-Sha256Base64 {
    param ([string]$Text)

    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($Text)
        return [Convert]::ToBase64String($sha.ComputeHash($bytes))
    }
    finally {
        $sha.Dispose()
    }
}

function Receive-WsJson {
    param (
        [System.Net.WebSockets.ClientWebSocket]$WebSocket,
        [System.Threading.CancellationToken]$CancellationToken
    )

    $buf = New-Object byte[] 4096
    $ms = New-Object System.IO.MemoryStream
    try {
        do {
            $seg = [ArraySegment[byte]]::new($buf)
            $res = $WebSocket.ReceiveAsync($seg, $CancellationToken).GetAwaiter().GetResult()
            if ($res.MessageType -eq [System.Net.WebSockets.WebSocketMessageType]::Close) {
                return $null
            }
            $ms.Write($buf, 0, $res.Count)
        } until ($res.EndOfMessage)

        $json = [System.Text.Encoding]::UTF8.GetString($ms.ToArray())
        return ($json | ConvertFrom-Json)
    }
    finally {
        $ms.Dispose()
    }
}

function Send-WsJson {
    param (
        [System.Net.WebSockets.ClientWebSocket]$WebSocket,
        [hashtable]$Payload,
        [System.Threading.CancellationToken]$CancellationToken
    )

    $json = $Payload | ConvertTo-Json -Depth 5 -Compress
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
    $seg = [ArraySegment[byte]]::new($bytes)
    $WebSocket.SendAsync(
        $seg,
        [System.Net.WebSockets.WebSocketMessageType]::Text,
        $true,
        $CancellationToken
    ).GetAwaiter().GetResult() | Out-Null
}

function Refresh-OBSBrowserSource {
    param (
        [string]$SourceName,
        [string]$HostUri,
        [string]$Password
    )

    $ws = [System.Net.WebSockets.ClientWebSocket]::new()
    $cts = [System.Threading.CancellationTokenSource]::new(5000)

    try {
        $ws.ConnectAsync([Uri]$HostUri, $cts.Token).GetAwaiter().GetResult() | Out-Null

        $hello = Receive-WsJson -WebSocket $ws -CancellationToken $cts.Token

        $identifyData = @{ rpcVersion = 1 }
        if ($hello.d.PSObject.Properties["authentication"] -and $hello.d.authentication) {
            $secret = Get-Sha256Base64 ($Password + $hello.d.authentication.salt)
            $identifyData.authentication = Get-Sha256Base64 ($secret + $hello.d.authentication.challenge)
        }
        Send-WsJson -WebSocket $ws -Payload @{ op = 1; d = $identifyData } -CancellationToken $cts.Token

        $null = Receive-WsJson -WebSocket $ws -CancellationToken $cts.Token

        $req = @{
            op = 6
            d  = @{
                requestType = "PressInputPropertiesButton"
                requestId   = [guid]::NewGuid().ToString()
                requestData = @{
                    inputName    = $SourceName
                    propertyName = "refreshnocache"
                }
            }
        }
        Send-WsJson -WebSocket $ws -Payload $req -CancellationToken $cts.Token
        $null = Receive-WsJson -WebSocket $ws -CancellationToken $cts.Token
    }
    finally {
        if ($ws.State -eq [System.Net.WebSockets.WebSocketState]::Open) {
            try {
                $ws.CloseAsync(
                    [System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure,
                    "Done",
                    [System.Threading.CancellationToken]::None
                ).GetAwaiter().GetResult() | Out-Null
            }
            catch { }
        }
        $ws.Dispose()
        $cts.Dispose()
    }
}

$oldCharacter = [string]::Empty

while ($true) {
    $Character = Get-Content -Path .\currentimage.txt
    if (-not ([bool](Get-Process -Name "main" -ErrorAction SilentlyContinue))) {
        break
    }

    if ($Character -ne $oldCharacter -and -not [string]::IsNullOrEmpty($Character)) {
        $oldCharacter = $Character

        $overlayFile = Join-Path $PSScriptRoot "Overlay.html" 
        if (-not (Test-Path -LiteralPath $overlayFile)) {
            throw "Overlay.html not found at '$overlayFile'."
        }

        $assetFile = Join-Path $PSScriptRoot "assets\images\$Character"
        if (-not (Test-Path -LiteralPath $assetFile)) {
            Write-Warning "Asset image not found at '$assetFile'."
        }

        $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
        $html = [System.IO.File]::ReadAllText($overlayFile, $utf8NoBom)
        $newImgTag = "<img id=`"bgImage`" src=`"./assets/images/$Character`" alt=`"`">"

        $imgPattern = '<img\b[^>]*>'
        if ($html -notmatch $imgPattern) {
            throw "Could not find <img> tag in '$overlayFile'."
        }

        $updatedHtml = [regex]::Replace($html, $imgPattern, $newImgTag, 1)
        [System.IO.File]::WriteAllText($overlayFile, $updatedHtml, $utf8NoBom)

        try {
            Refresh-OBSBrowserSource -SourceName $SourceName -HostUri $HostUri -Password $Password
        }
        catch {
            Write-Warning "Updated Overlay.html, but could not refresh OBS source '$SourceName': $_"
        }
    }
    Start-Sleep -Milliseconds 250
}

Remove-Item ".\currentimage.txt"
Remove-Item ".\log.txt"
