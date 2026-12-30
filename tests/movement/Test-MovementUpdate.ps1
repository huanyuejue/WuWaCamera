# Run in a fresh PowerShell 7 process per client. Use the offline contracts projection,
# never live game files. LoadFrom binds same-named assemblies for the life of the process.
#requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$Contracts,
    [string]$NativeResult="$PSScriptRoot/../../build-movement/ActionAnchorTests.txt",
    [Parameter(Mandatory)][string]$Helpers
)
$ErrorActionPreference='Stop'
$assembly=@{}
foreach($file in Get-ChildItem -LiteralPath $Contracts -Filter *.dll){
    $loaded=[Reflection.Assembly]::LoadFrom($file.FullName)
    if($loaded.Location -ne $file.FullName){throw "Already loaded from another snapshot: $($loaded.Location)"}
    $assembly[$file.BaseName]=$loaded
}
$game=$assembly['Aki.Game']
foreach($key in 'Aki.Game','Aki.Core','UnrealEngine'){
    if(!$assembly[$key]){throw "Missing $key in $Contracts"}
    "$key $($assembly[$key].ManifestModule.ModuleVersionId)"
}

$native=Get-Content -LiteralPath $NativeResult -Raw | ConvertFrom-Json
if($native.status -ne 'PASS'){throw 'Native action test did not pass'}
foreach($typeName in 'ECharPositionState','ECharMoveState'){
    $actual=$game.GetType($typeName,$true)
    if(!$native.$typeName){throw "Rebuild ActionAnchorTests with $typeName mapping"}
    foreach($entry in $native.$typeName.PSObject.Properties){
        $member=$actual.GetField($entry.Name)
        if(!$member -or $member.GetRawConstantValue() -ne $entry.Value){
            throw "Native mapping changed: $typeName.$($entry.Name)"
        }
    }
}
'Native mecha mapping PASS'

# Use the exact capability checks in the three DLLs extracted from the candidate ZIP.
$capabilities=[ordered]@{ManagedFacing=@('FACING');ManagedViewGuard=@('VIEW','ZOOM','SHOULDER');ImmersiveHud=@('HUD')}
foreach($name in $capabilities.Keys){
    $files=@(Get-ChildItem -LiteralPath $Helpers -Recurse -File -Filter "WuWaCamera.$name.dll")
    if($files.Count -ne 1){throw "Expected exactly one $name helper in $Helpers"}
    $helper=[Reflection.Assembly]::LoadFrom($files[0].FullName)
    if($helper.Location -ne $files[0].FullName){throw "Already loaded another $name"}
    $compat=$helper.GetType('WuWaCamera.ManagedCompatibility',$true)
    $caps=$helper.GetType('WuWaCamera.CapabilityCompatibility',$true)
    $result=$compat::BindAssemblies($game,$assembly['Aki.Core'],$assembly['UnrealEngine'])
    if($result -ne 'PASS'){throw "$name $result"}
    $compat::Verify()
    foreach($capability in $capabilities[$name]){
        $result=$caps::Check($capability)
        if($result -ne 'PASS'){throw "$capability $result"}
        "$capability PASS"
    }
    if($name -eq 'ImmersiveHud'){continue}
    foreach($typeName in 'ECharPositionState','ECharMoveState','ECharDirectionState'){
        $actual=$game.GetType($typeName,$true)
        $expected=$helper.GetType("WuWaCamera.$typeName",$true)
        foreach($field in $expected.GetFields('Static,NonPublic')){
            $member=$actual.GetField($field.Name)
            if(!$member -or !$member.IsLiteral -or $member.GetRawConstantValue() -ne $field.GetRawConstantValue()){
                throw "$name movement state changed: $typeName.$($field.Name)"
            }
        }
    }
}

# Experimental projection is optional at runtime. Report drift here without changing startup.
$inputType=$game.GetType('CharacterInputComponent',$true)
$scratch=$inputType.GetField('TempVector2','NonPublic,Instance')
if(!$scratch){throw 'Missing CharacterInputComponent.TempVector2'}
$vector=$scratch.FieldType
$projection=$inputType.GetMethod('CalculateMoveDirection','NonPublic,Instance',$null,[type[]]@($vector),$null)
if(!$projection -or $projection.ReturnType -ne [void]){throw 'CalculateMoveDirection signature changed'}
$factory=$vector.GetMethod('Create','Public,Static',$null,[type[]]@([double],[double],[double]),$null)
if(!$factory -or $factory.ReturnType -ne $vector){throw 'Vector.Create signature changed'}
foreach($axis in 'X','Y'){
    if(!$vector.GetMember($axis,'Public,NonPublic,Instance').Length){throw "Missing Vector.$axis"}
}
$jet=$game.GetType('CharacterJetFlightComponent',$true)
$focus=$jet.GetMethod('IsInFocusMode','Public,NonPublic,Instance',$null,[type[]]@(),$null)
if(!$focus -or $focus.ReturnType -ne [bool]){throw 'IsInFocusMode signature changed'}
foreach($pair in @('MechaMoveComponent.InWater','MechaMoveComponent.JetFlightComp',
    'MechaSplineMoveComponent.InMechaAirPassage','MechaPerformComponent.CurMode',
    'Aki.Game.NewWorld.Player.Component.MechaStuntSessionComponent.CurrentSession')){
    $typeName,$memberName=$pair -split '\.(?=[^.]+$)'
    if(!$game.GetType($typeName,$true).GetMember($memberName,'Public,NonPublic,Instance').Length){throw "Missing $pair"}
}
'Movement states, projection and mecha signals PASS'
