[CmdletBinding(DefaultParameterSetName = 'Compare')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Compare')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Compare')][string]$Current,
    [Parameter(ParameterSetName = 'Compare')][string]$Coverage,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-BackendSchema {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected an OpenAPI object.' }
    $options = @{ InputObject = $Json }
    if ((Get-Command ConvertFrom-Json).Parameters.ContainsKey('DateKind')) { $options.DateKind = 'String' }
    $document = ConvertFrom-Json @options
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $document -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'OpenAPI JSON conversion changed the input.' }
    $null = Get-OpenApiPaths $document
    return $document
}

function Get-OpenApiPaths {
    param($Document)
    if ($Document -is [System.Management.Automation.PSCustomObject]) {
        foreach ($property in $Document.PSObject.Properties) {
            if ([StringComparer]::Ordinal.Equals($property.Name, 'paths') -and
                $property.Value -is [System.Management.Automation.PSCustomObject]) { return $property.Value }
        }
    }
    throw 'Expected an OpenAPI paths object.'
}

function Get-SchemaLeaves {
    param($Value, [string]$Path, $Leaves)
    if ($null -eq $Value) { $Leaves[$Path] = 'null:'; return }
    if ($Value -is [System.Management.Automation.PSCustomObject]) {
        $Leaves[$Path] = 'object'
        foreach ($property in $Value.PSObject.Properties) {
            $segment = $property.Name.Replace('~', '~0').Replace('/', '~1')
            Get-SchemaLeaves $property.Value "$Path/$segment" $Leaves
        }
    } elseif ($Value -is [array]) {
        $Leaves[$Path] = 'array'
        for ($index = 0; $index -lt $Value.Length; $index++) {
            Get-SchemaLeaves $Value[$index] "$Path/$index" $Leaves
        }
    } else {
        $Leaves[$Path] = 'value:' + (ConvertTo-Json -InputObject $Value -Compress)
    }
}

function Compare-Schema {
    param($Before, $After)
    $null = Get-OpenApiPaths $Before
    $null = Get-OpenApiPaths $After
    $left = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    $right = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    Get-SchemaLeaves $Before '' $left
    Get-SchemaLeaves $After '' $right
    $keys = [System.Collections.Generic.HashSet[string]]::new($left.Keys, [StringComparer]::Ordinal)
    $keys.UnionWith($right.Keys)
    $ordered = [string[]]@($keys)
    [Array]::Sort($ordered, [StringComparer]::Ordinal)
    foreach ($key in $ordered) {
        $change = if (!$left.ContainsKey($key)) { 'added' }
            elseif (!$right.ContainsKey($key)) { 'removed' }
            elseif (![StringComparer]::Ordinal.Equals($left[$key], $right[$key])) { 'changed' } else { $null }
        if ($change) { [pscustomobject]@{ Change = $change; Path = $key } }
    }
}

function New-CoverageIndex {
    param([string[]]$Rows)
    $index = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    foreach ($row in $Rows) {
        $cells = $row -split '(?<!\\)\|'
        if ($cells.Length -lt 7) { continue }
        $implementation = $cells[5].Trim()
        $references = @([regex]::Matches($implementation, '`([^`]+)`') | ForEach-Object { $_.Groups[1].Value })
        $entry = [pscustomobject]@{ RouteCell = $cells[3]; Candidate = [pscustomobject]@{
            Id = $cells[1].Trim(); Backend = $cells[2].Trim(); Implementation = $implementation
            OptionCandidates = @($references | Where-Object { $_ -match '^--[a-z][a-z0-9-]*$' })
            TestCandidates = @($references | Where-Object { $_ -match '^ExceptionSafeMain\.|^test/' }) } }
        $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($match in [regex]::Matches($cells[3], '`([^`]+)`')) {
            $route = $match.Groups[1].Value
            if (!$seen.Add($route)) { continue }
            if (!$index.ContainsKey($route)) { $index.Add($route, [System.Collections.Generic.List[object]]::new()) }
            $index[$route].Add($entry)
        }
    }
    return ,$index
}

function Find-CoverageCandidates {
    param($Index, [string]$Route, [string]$Method)
    if (!$Index.ContainsKey($Route)) { return }
    foreach ($entry in $Index[$Route]) {
        if (!$Method -or $entry.RouteCell -match "(?i)\b$([regex]::Escape($Method))\s+``") {
            $entry.Candidate
        }
    }
}

function Get-LocalSchemaReferences {
    param($Value)
    if ($Value -is [System.Management.Automation.PSCustomObject]) {
        foreach ($property in $Value.PSObject.Properties) {
            if ($property.Name -ceq '$ref' -and $property.Value -is [string]) {
                $property.Value
            } else {
                Get-LocalSchemaReferences $property.Value
            }
        }
    } elseif ($Value -is [array]) {
        foreach ($item in $Value) { Get-LocalSchemaReferences $item }
    }
}

function Get-SchemaPointerPath {
    param([string]$Reference)
    if (!$Reference.StartsWith('#', [StringComparison]::Ordinal)) { return $null }
    $pointer = [Uri]::UnescapeDataString($Reference.Substring(1))
    if ($pointer.Length -eq 0) { return '' }
    if (!$pointer.StartsWith('/', [StringComparison]::Ordinal)) { return $null }
    return $pointer
}

function Resolve-SchemaPointer {
    param($Document, [string]$Pointer, $PropertyIndexes)
    $pointerPath = Get-SchemaPointerPath $Pointer
    if ($null -eq $pointerPath) { return $null }
    if ($pointerPath.Length -eq 0) { return ,$Document }
    $value = $Document
    $location = '#'
    foreach ($segment in $pointerPath.Substring(1).Split('/')) {
        if ($segment -match '~(?![01])') { return $null }
        $name = $segment.Replace('~1', '/').Replace('~0', '~')
        $index = 0
        if ($value -is [array] -and $name -cmatch '^(0|[1-9][0-9]*)$' -and
            [int]::TryParse($name, [ref]$index) -and $index -lt $value.Length) {
            $value = $value[$index]
        } elseif ($value -is [System.Management.Automation.PSCustomObject]) {
            if (!$PropertyIndexes.ContainsKey($location)) {
                $properties = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
                foreach ($property in $value.PSObject.Properties) { $properties.Add($property.Name, $property) }
                $PropertyIndexes.Add($location, $properties)
            }
            $properties = $PropertyIndexes[$location]
            if (!$properties.ContainsKey($name)) { return $null }
            $value = $properties[$name].Value
        } else { return $null }
        $location += "/$segment"
    }
    return ,$value
}

function Get-SchemaRouteReferences {
    param($Document)
    $routes = [System.Collections.Generic.List[object]]::new()
    $propertyIndexes = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    $resolvedReferences = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    $paths = Get-OpenApiPaths $Document
    foreach ($route in $paths.PSObject.Properties) {
        $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        $pending = [System.Collections.Generic.Queue[string]]::new()
        foreach ($reference in @(Get-LocalSchemaReferences $route.Value)) { $pending.Enqueue($reference) }
        $unresolved = $false
        while ($pending.Count -gt 0) {
            $reference = $pending.Dequeue()
            if (!$seen.Add($reference)) { continue }
            if ($null -eq (Get-SchemaPointerPath $reference)) { $unresolved = $true; continue }
            if (!$resolvedReferences.ContainsKey($reference)) {
                $value = Resolve-SchemaPointer $Document $reference $propertyIndexes
                $resolvedReferences.Add($reference, [pscustomobject]@{
                    Missing = $null -eq $value
                    Nested = @(if ($null -ne $value) { Get-LocalSchemaReferences $value })
                })
            }
            $resolved = $resolvedReferences[$reference]
            if ($resolved.Missing) { $unresolved = $true; continue }
            foreach ($nested in $resolved.Nested) { $pending.Enqueue($nested) }
        }
        $routes.Add([pscustomobject]@{ Route = $route.Name; References = $seen; Unresolved = $unresolved })
    }
    return $routes
}

function New-ReferenceIndex {
    param($Routes)
    $exact = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    $prefixes = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    foreach ($route in $Routes) {
        foreach ($reference in $route.References) {
            $pointer = Get-SchemaPointerPath $reference
            if ($null -eq $pointer) { continue }
            if (!$exact.ContainsKey($pointer)) {
                $exact.Add($pointer, [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal))
            }
            [void]$exact[$pointer].Add($route.Route)
            for ($position = 0; $position -le $pointer.Length; ++$position) {
                if ($position -lt $pointer.Length -and $pointer[$position] -ne '/') { continue }
                $prefix = $pointer.Substring(0, $position)
                if (!$prefixes.ContainsKey($prefix)) {
                    $prefixes.Add($prefix, [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal))
                }
                [void]$prefixes[$prefix].Add($route.Route)
            }
        }
    }
    [pscustomobject]@{ Exact = $exact; Prefixes = $prefixes }
}

function Find-ReferencedRoutes {
    param($Index, [string]$Path)
    $found = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    if ($Index.Prefixes.ContainsKey($Path)) { $found.UnionWith($Index.Prefixes[$Path]) }
    if ($Index.Exact.ContainsKey('')) { $found.UnionWith($Index.Exact['']) }
    $ancestor = $Path
    while ($ancestor.LastIndexOf('/') -gt 0) {
        $ancestor = $ancestor.Substring(0, $ancestor.LastIndexOf('/'))
        if ($Index.Exact.ContainsKey($ancestor)) { $found.UnionWith($Index.Exact[$ancestor]) }
    }
    foreach ($route in $found) { $route }
}

function Get-ChangeRouteCandidates {
    param($Index, [string]$Path, [string]$DirectRoute, [string]$Method)
    $routes = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $referenced = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    if ($DirectRoute) { [void]$routes.Add($DirectRoute) }
    foreach ($route in @(Find-ReferencedRoutes $Index $Path)) {
        [void]$routes.Add($route)
        [void]$referenced.Add($route)
    }
    foreach ($route in $routes) {
        [pscustomobject]@{ Route = $route; Method = if ($route -ceq $DirectRoute -and !$referenced.Contains($route)) { $Method } else { $null } }
    }
}

function Get-ChangeReviewLevel {
    param([string]$Change, [string]$Path)
    # A structural comparison cannot establish full API compatibility.
    if ($Path -match '/deprecated$') { return 'deprecation-review' }
    if ($Change -eq 'removed' -and $Path -match '^/paths/[^/]+/(get|post|put|patch|delete|head|options|trace)(/|$)') {
        return 'potentially-breaking'
    }
    if ($Path -match '/(required|type|enum|nullable|minimum|maximum|oneOf|anyOf|allOf)(/|$)') {
        return 'potentially-breaking'
    }
    if ($Change -eq 'added' -and $Path -match '^/paths/[^/]+/(get|post|put|patch|delete|head|options|trace)$') {
        return 'additive-candidate'
    }
    return 'review'
}

if ($SelfTest) {
    $dated = Read-BackendSchema '{"paths":{},"info":{"version":"2026-12-18T00:00:00Z"}}'
    if ($dated.info.version -isnot [string] -or $dated.info.version -cne '2026-12-18T00:00:00Z') {
        throw 'Schema strings must remain strings.'
    }
    foreach ($invalid in @('{"paths":{},"pat\u0068s":{}}',
        '{"paths":{"/a":{"get":{"minimum":0.12345678901234567890123456789}}}}',
        '{"Paths":{}}', '[]')) {
        $rejected = $false
        try { Read-BackendSchema $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous OpenAPI input must be rejected.' }
    }
    $validSchema = Read-BackendSchema '{"paths":{"/a":{"get":{"minimum":0.5}}}}'
    if (@(Compare-Schema $validSchema $validSchema).Count) { throw 'Valid schema comparison failed.' }
    foreach ($invalid in @('null', '[]', '{"Paths":{}}', '{"paths":[]}', '{"paths":null}', '{"paths":"invalid"}')) {
        $rejected = $false
        try { $null = Get-OpenApiPaths ($invalid | ConvertFrom-Json) } catch { $rejected = $true }
        if (!$rejected) { throw 'Invalid paths document was accepted.' }
    }
    $before = '{"paths":{"/generate":{"post":{"parameters":[{"name":"seed"}]}}},"components":{"schemas":{"A":{"type":"string"}}}}' | ConvertFrom-Json
    $same = '{"components":{"schemas":{"A":{"type":"string"}}},"paths":{"/generate":{"post":{"parameters":[{"name":"seed"}]}}}}' | ConvertFrom-Json
    if (@(Compare-Schema $before $same).Count -ne 0) { throw 'Object order affected comparison.' }
    $after = '{"paths":{"/generate":{"post":{"parameters":[{"name":"temperature"}],"required":true}}},"components":{"schemas":{"A":{"type":"integer"}}}}' | ConvertFrom-Json
    $diff = @(Compare-Schema $before $after)
    if ($diff.Count -ne 3 -or !($diff | Where-Object { $_.Path -eq '/components/schemas/A/type' -and $_.Change -eq 'changed' })) {
        throw 'Changed fields were not detected.'
    }
    $removed = '{"paths":{}}' | ConvertFrom-Json
    if (!(@(Compare-Schema $before $removed) | Where-Object { $_.Change -eq 'removed' })) { throw 'Removal was not detected.' }
    $caseBefore = '{"paths":{"/a":{}},"value":null}' | ConvertFrom-Json
    $caseAfter = '{"paths":{"/A":{}},"value":"null"}' | ConvertFrom-Json
    $caseDiff = @(Compare-Schema $caseBefore $caseAfter)
    if (!($caseDiff | Where-Object { $_.Path -eq '/value' -and $_.Change -eq 'changed' }) -or
        !($caseDiff | Where-Object { $_.Path -ceq '/paths/~1a' -and $_.Change -eq 'removed' })) {
        throw 'Case-sensitive paths or null types were not distinguished.'
    }
    $unicodeBefore = [pscustomobject]@{ paths = [pscustomobject]@{}; value = [string][char]0x00e9 }
    $unicodeAfter = [pscustomobject]@{ paths = [pscustomobject]@{}; value = 'e' + [char]0x0301 }
    $unicodeDiff = @(Compare-Schema $unicodeBefore $unicodeAfter)
    if ($unicodeDiff.Count -ne 1 -or $unicodeDiff[0].Path -cne '/value' -or $unicodeDiff[0].Change -ne 'changed') {
        throw 'Distinct Unicode strings compared equal.'
    }
    $rows = @('| ABC-001 | sample | POST `/a` | input | adapter | status |', '| ABC-002 | sample | GET `/abc` | input | adapter | status |')
    $index = New-CoverageIndex $rows
    $matches = @(Find-CoverageCandidates $index '/a')
    if ($matches.Count -ne 1 -or $matches[0].Id -ne 'ABC-001') { throw 'Route matching failed.' }
    if (@(Find-CoverageCandidates $index '/a' 'get').Count -ne 0 -or
        @(Find-CoverageCandidates $index '/a' 'post').Count -ne 1) { throw 'Method matching failed.' }
    $referenceIndex = New-CoverageIndex @('| ABC-003 | sample | POST `/b` | input | `--sample` `test/a.cpp` | status |')
    $references = @(Find-CoverageCandidates $referenceIndex '/b')
    if ($references[0].OptionCandidates[0] -ne '--sample' -or $references[0].TestCandidates[0] -ne 'test/a.cpp') {
        throw 'Candidate references were not detected.'
    }
    $linked = @'
{"paths":{"/a":{"post":{"schema":{"$ref":"#/components/schemas/A"}}},"/b":{"get":{"$ref":"#/components/schemas/B"}},"/external":{"get":{"$ref":"other.json#/X"}}},"components":{"schemas":{"A":{"properties":{"next":{"$ref":"#/components/schemas/B"}}},"B":{"properties":{"back":{"$ref":"#/components/schemas/A"},"a/b":{"type":"string"}}}}}}
'@ | ConvertFrom-Json
    $routes = @(Get-SchemaRouteReferences $linked)
    $pointerFixture = '{"components":{"a/b":{"~key":["first","second"]},"plain":{"value":"ok"}}}' | ConvertFrom-Json
    $indexes = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    if ((Resolve-SchemaPointer $pointerFixture '#/components/a~1b/~0key/1' $indexes) -cne 'second' -or
        (Resolve-SchemaPointer $pointerFixture '#%2Fcomponents%2Fplain%2Fvalue' $indexes) -cne 'ok') {
        throw 'Escaped pointer resolution failed.'
    }
    if ((Resolve-SchemaPointer $pointerFixture '#/components%2Fplain%2Fvalue' $indexes) -cne 'ok' -or
        $null -ne (Resolve-SchemaPointer $pointerFixture '#/components/a~1b/~0key/01' $indexes) -or
        $null -ne (Resolve-SchemaPointer $pointerFixture '#/components/a~2b' $indexes) -or
        $null -ne (Resolve-SchemaPointer $pointerFixture '#/components/a~1b/~0key/99999999999999999999' $indexes)) {
        throw 'Pointer encoding or array index validation failed.'
    }
    $referenceIndex = New-ReferenceIndex $routes
    $affected = @(Find-ReferencedRoutes $referenceIndex '/components/schemas/B/properties/a~1b/type')
    if ($affected.Count -ne 2 -or $affected -notcontains '/a' -or $affected -notcontains '/b' -or
        !($routes | Where-Object { $_.Route -eq '/external' -and $_.Unresolved })) {
        throw 'Transitive, cyclic or external references were not handled.'
    }
    if (@(Find-ReferencedRoutes $referenceIndex '/components/schemas/Other').Count -ne 0) { throw 'Unrelated schema matched.' }
    $rootReference = '{"paths":{"/root":{"get":{"$ref":"#"}},"/other":{"get":{}}},"components":{"schemas":{"A":{"type":"string"}}}}' | ConvertFrom-Json
    $rootRoutes = @(Get-SchemaRouteReferences $rootReference)
    $rootIndex = New-ReferenceIndex $rootRoutes
    $rootAffected = @(Find-ReferencedRoutes $rootIndex '/components/schemas/A/type')
    if ($null -eq (Resolve-SchemaPointer $rootReference '#' $indexes) -or
        ($rootRoutes | Where-Object Route -eq '/root').Unresolved -or
        $rootAffected.Count -ne 1 -or $rootAffected[0] -cne '/root') {
        throw 'Root pointer or recursive root reference was not handled.'
    }
    $pathCandidates = @(Get-ChangeRouteCandidates $rootIndex '/paths/~1other/get' '/other' 'get')
    if ($pathCandidates.Count -ne 2 -or
        !($pathCandidates | Where-Object { $_.Route -ceq '/other' -and $_.Method -ceq 'get' }) -or
        !($pathCandidates | Where-Object { $_.Route -ceq '/root' -and $null -eq $_.Method })) {
        throw 'Direct and referenced routes were not both retained.'
    }
    $selfReference = '{"paths":{"/a":{"get":{"$ref":"#/paths/~1a/post"},"post":{"type":"string"}}}}' | ConvertFrom-Json
    $selfIndex = New-ReferenceIndex @(Get-SchemaRouteReferences $selfReference)
    $selfCandidates = @(Get-ChangeRouteCandidates $selfIndex '/paths/~1a/post/type' '/a' 'post')
    if ($selfCandidates.Count -ne 1 -or $null -ne $selfCandidates[0].Method) {
        throw 'A same-route reference must retain all methods as review candidates.'
    }
    foreach ($path in '', '/', '/components', '/components/schemas/A', '/components/schemas/A/type',
        '/components/schemas/AB', '/components/schemas/B/properties/a~1b') {
        $expected = @(foreach ($route in $routes) {
            foreach ($reference in $route.References) {
                if (!$reference.StartsWith('#/')) { continue }
                $pointer = [Uri]::UnescapeDataString($reference.Substring(1))
                if ($path -ceq $pointer -or $path.StartsWith("$pointer/", [StringComparison]::Ordinal) -or
                    $pointer.StartsWith("$path/", [StringComparison]::Ordinal)) { $route.Route; break }
            }
        })
        $expected = @($expected | Sort-Object -Unique)
        $actual = @(Find-ReferencedRoutes $referenceIndex $path | Sort-Object -Unique)
        if (($expected -join ',') -cne ($actual -join ',')) { throw 'Reference index differs from direct lookup.' }
    }
    if ((Get-ChangeReviewLevel 'removed' '/paths/~1a/post') -ne 'potentially-breaking' -or
        (Get-ChangeReviewLevel 'added' '/paths/~1b/get') -ne 'additive-candidate' -or
        (Get-ChangeReviewLevel 'changed' '/paths/~1a/post/deprecated') -ne 'deprecation-review' -or
        (Get-ChangeReviewLevel 'changed' '/components/schemas/A/type') -ne 'potentially-breaking' -or
        (Get-ChangeReviewLevel 'changed' '/info/description') -ne 'review') { throw 'Review classification failed.' }
    'Schema comparison self-test passed.'
} else {
    $before = Read-BackendSchema (Get-Content -LiteralPath $Previous -Raw -Encoding UTF8)
    $after = Read-BackendSchema (Get-Content -LiteralPath $Current -Raw -Encoding UTF8)
    $changes = @(Compare-Schema $before $after)
    if (!$Coverage) { $changes; return }
    $rows = @(Get-Content -LiteralPath $Coverage -Encoding UTF8 | Where-Object { $_ -match '^\| [A-Z]+-\d+ \|' })
    $coverageIndex = New-CoverageIndex $rows
    $references = @(Get-SchemaRouteReferences $before) + @(Get-SchemaRouteReferences $after)
    $referenceIndex = New-ReferenceIndex $references
    $hasUnresolvedReferences = $references.Unresolved -contains $true
    foreach ($change in $changes) {
        $segments = $change.Path.Split('/')
        $route = if ($segments.Length -gt 2 -and $segments[1] -eq 'paths') {
            $segments[2].Replace('~1', '/').Replace('~0', '~')
        } else { $null }
        $method = if ($segments.Length -gt 3 -and $segments[3] -cin @('get','post','put','patch','delete','head','options','trace')) { $segments[3] } else { $null }
        $routeCandidates = @(Get-ChangeRouteCandidates $referenceIndex $change.Path $route $method)
        $affectedRoutes = @($routeCandidates | ForEach-Object { $_.Route } | Sort-Object -Unique)
        $candidates = @(foreach ($affectedRoute in $routeCandidates) {
            Find-CoverageCandidates $coverageIndex $affectedRoute.Route $affectedRoute.Method
        })
        $candidates = @($candidates | Sort-Object Id -Unique)
        $ids = @($candidates | ForEach-Object { $_.Id })
        [pscustomobject]@{
            Change = $change.Change
            Path = $change.Path
            Route = $route
            Method = $method
            ReviewLevel = Get-ChangeReviewLevel $change.Change $change.Path
            ReferencedRoutes = $affectedRoutes
            CandidateIds = $ids -join ','
            Candidates = @($candidates)
            Review = if ($null -eq $route -and $hasUnresolvedReferences) { 'Review referenced candidates and unresolved references manually' }
                elseif ($null -eq $route -and $ids.Count -eq 0) { 'Shared schema or unmapped reference: review manually' }
                elseif ($ids.Count -eq 0) { 'Unmapped route: review manually' }
                else { 'Review candidate adapters, options, tests and documentation' }
        }
    }
}
