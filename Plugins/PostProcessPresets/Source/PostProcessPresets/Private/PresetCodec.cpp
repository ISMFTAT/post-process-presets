#include "PresetCodec.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Engine/BlendableInterface.h"
#include "Engine/Scene.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

#define LOCTEXT_NAMESPACE "PostProcessPresetsCodec"

namespace PPPresets
{
namespace Codec
{
using FValue = TSharedPtr<FJsonValue>;
using FObject = TSharedPtr<FJsonObject>;

constexpr int32 MaxBlendables = 256;
constexpr int32 MaxJsonDepth = 24;
constexpr int32 FormatVersion = 1;
const TCHAR* const FormatTag = TEXT("UE.PostProcessPreset");
const TCHAR* const DefaultBaseTag = TEXT("engine-defaults");

bool SameVal(const FJsonValue& Left, const FJsonValue& Right);

bool SameObj(const FJsonObject& Left, const FJsonObject& Right)
{
    if (Left.Values.Num() != Right.Values.Num()) { return false; }
    for (const auto& Pair : Left.Values)
    {
        const auto Match = Right.Values.CreateConstKeyIterator(Pair.Key);
        if (!Match || !FStringView(Pair.Key).Equals(FStringView(Match.Key()), ESearchCase::CaseSensitive) ||
            !SameVal(*Pair.Value, *Match.Value()))
        {
            return false;
        }
    }
    return true;
}

bool SameVal(const FJsonValue& Left, const FJsonValue& Right)
{
    if (Left.Type != Right.Type) { return false; }
    switch (Left.Type)
    {
    case EJson::String:

        return Left.AsString().Equals(Right.AsString(), ESearchCase::CaseSensitive);
    case EJson::Object:
        return SameObj(*Left.AsObject(), *Right.AsObject());
    case EJson::Array:
    {
        const auto& A = Left.AsArray();
        const auto& B = Right.AsArray();
        if (A.Num() != B.Num()) { return false; }
        for (int32 Index = 0; Index < A.Num(); ++Index)
        {
            if (!SameVal(*A[Index], *B[Index])) { return false; }
        }
        return true;
    }
    default:
        return FJsonValue::CompareEqual(Left, Right);
    }
}

bool Fail(FText& Error, const FText& Reason)
{
    Error = Reason;
    return false;
}

bool BadField(FText& Error, const FString& Field)
{
    return Fail(Error, FText::Format(LOCTEXT("InvalidField", "Invalid or unsupported value for {0}."), FText::FromString(Field)));
}

bool ValidName(const FString& Name)
{
    if (Name.IsEmpty() || Name.Len() > MaxNameChars) { return false; }
    for (TCHAR Ch : Name)
    {
        if (Ch < 32 || Ch == 127) { return false; }
    }
    return true;
}

bool SafeJsonSize(const FString& Input)
{
    if (Input.IsEmpty() || Input.Len() > MaxPresetChars) { return false; }

    int32 Depth = 0;
    bool bString = false;
    bool bEscape = false;
    for (TCHAR Ch : Input)
    {
        if (bEscape) { bEscape = false; }
        else if (bString && Ch == TEXT('\\')) { bEscape = true; }
        else if (Ch == TEXT('"')) { bString = !bString; }
        else if (!bString && (Ch == TEXT('{') || Ch == TEXT('[')))
        {
            if (++Depth > MaxJsonDepth) { return false; }
        }
        else if (!bString && (Ch == TEXT('}') || Ch == TEXT(']')))
        {
            if (--Depth < 0) { return false; }
        }
    }
    return !bString && Depth == 0;
}

bool IsSetting(const FProperty& Prop)
{
    return Prop.HasAnyPropertyFlags(CPF_Edit | CPF_Interp) && !Prop.HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient)
        && !Prop.GetName().EndsWith(TEXT("_DEPRECATED"));
}

bool CanSharePath(const FString& Path)
{
    if (Path.Len() >= NAME_SIZE || Path.Contains(TEXT(":")) || Path.Contains(TEXT("//")) ||
        Path.StartsWith(TEXT("/Temp/")) || Path.StartsWith(TEXT("/Memory/")) || Path.StartsWith(TEXT("/Script/")))
    {
        return false;
    }
    FString Package, Object;
    if (!Path.Split(TEXT("."), &Package, &Object) || Package.IsEmpty() || Object.IsEmpty() ||
        Package == TEXT("/Engine/Transient") || !FPackageName::IsValidTextForLongPackageName(Package))
    {
        return false;
    }

    int32 LastSlash;
    if (!Package.FindLastChar(TEXT('/'), LastSlash) || LastSlash < 1) { return false; }
    for (TCHAR Ch : Object)
    {
        if (Ch < 32 || FCString::Strchr(INVALID_OBJECTNAME_CHARACTERS, Ch) ||
            FCString::Strchr(TEXT("./\\"), Ch)) { return false; }
    }
    return true;
}

FValue SaveAsset(UObject* Asset, TArray<FString>& Dependencies)
{
    if (!Asset) { return MakeShared<FJsonValueNull>(); }
    const FString Path = Asset->GetPathName();
    if (!Asset->IsAsset() || Asset->GetOutermost()->HasAnyPackageFlags(PKG_ContainsMap | PKG_PlayInEditor) ||
        !CanSharePath(Path))
    {
        return nullptr;
    }
    Dependencies.AddUnique(Path);
    return MakeShared<FJsonValueString>(Path);
}

struct FReadContext
{
    bool bResolve = false;
    TArray<FString> Dependencies;
    TArray<FString> Missing;
    TArray<FString> Unknown;
};

bool ReadAsset(const FValue& Val, UClass* Expected, bool bBlendable, FReadContext& Context,
    UObject*& Result, bool& bMissing)
{
    Result = nullptr;
    bMissing = false;
    if (Val->IsNull()) { return true; }
    if (Val->Type != EJson::String) { return false; }
    const FString& Path = Val->AsString();
    if (!CanSharePath(Path)) { return false; }
    Context.Dependencies.AddUnique(Path);
    if (!Context.bResolve) { return true; }

    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 1
    const FAssetData Data = Registry.GetAssetByObjectPath(FName(*Path));
#else
    const FAssetData Data = Registry.GetAssetByObjectPath(FSoftObjectPath(Path));
#endif
    if (Data.IsValid() && (Data.PackageFlags & (PKG_ContainsMap | PKG_PlayInEditor)) == 0 && !Data.IsRedirector())
    {
        UClass* Class = Data.GetClass();
        if (Class && Class->IsChildOf(Expected) && (!bBlendable || Class->ImplementsInterface(UBlendableInterface::StaticClass())))
        {
            Result = Data.GetAsset();
        }
    }
    if (!Result || !Result->IsA(Expected) || (bBlendable && !Result->GetClass()->ImplementsInterface(UBlendableInterface::StaticClass())))
    {
        Result = nullptr;
        bMissing = true;
        Context.Missing.AddUnique(Path);
    }
    return true;
}

FValue SaveField(const FProperty& Prop, const void* Container, TArray<FString>& Dependencies);

FValue SaveScalar(const FProperty& Prop, const void* Data, TArray<FString>& Dependencies)
{
    if (const auto* Bool = CastField<FBoolProperty>(&Prop))
    {
        return MakeShared<FJsonValueBoolean>(Bool->GetPropertyValue(Data));
    }
    if (const auto* Enum = CastField<FEnumProperty>(&Prop))
    {
        const int64 Index = Enum->GetUnderlyingProperty()->GetSignedIntPropertyValue(Data);
        return MakeShared<FJsonValueString>(Enum->GetEnum()->GetNameStringByValue(Index));
    }
    if (const auto* Number = CastField<FNumericProperty>(&Prop))
    {
        if (const UEnum* Enum = Number->GetIntPropertyEnum())
        {
            return MakeShared<FJsonValueString>(Enum->GetNameStringByValue(Number->GetSignedIntPropertyValue(Data)));
        }
        const double Value = Number->IsFloatingPoint() ? Number->GetFloatingPointPropertyValue(Data) :
            static_cast<double>(Number->GetSignedIntPropertyValue(Data));
        if (!FMath::IsFinite(Value)) { return nullptr; }
        return MakeShared<FJsonValueNumber>(Value);
    }
    if (const auto* Object = CastField<FObjectPropertyBase>(&Prop))
    {
        return SaveAsset(Object->GetObjectPropertyValue(Data), Dependencies);
    }
    if (const auto* Struct = CastField<FStructProperty>(&Prop))
    {
        if (Struct->Struct == FWeightedBlendables::StaticStruct())
        {
            TArray<FValue> Items;
            const auto& Blendables = *static_cast<const FWeightedBlendables*>(Data);
            if (Blendables.Array.Num() > MaxBlendables) { return nullptr; }
            for (const FWeightedBlendable& Blend : Blendables.Array)
            {
                auto Asset = SaveAsset(Blend.Object, Dependencies);
                if (!Asset || !FMath::IsFinite(Blend.Weight)) { return nullptr; }
                auto Item = MakeShared<FJsonObject>();
                Item->SetField(TEXT("asset"), Asset);
                Item->SetNumberField(TEXT("weight"), Blend.Weight);
                Items.Add(MakeShared<FJsonValueObject>(Item));
            }
            return MakeShared<FJsonValueArray>(Items);
        }
        auto Obj = MakeShared<FJsonObject>();
        for (TFieldIterator<FProperty> Field(Struct->Struct); Field; ++Field)
        {
            if (Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated)) { continue; }
            FValue Value = SaveField(**Field, Data, Dependencies);
            if (!Value) { return nullptr; }
            Obj->SetField(Field->GetName(), Value);
        }
        if (Obj->Values.IsEmpty()) { return nullptr; }
        return MakeShared<FJsonValueObject>(Obj);
    }
    return nullptr;
}

FValue SaveField(const FProperty& Prop, const void* Container, TArray<FString>& Dependencies)
{
    if (Prop.ArrayDim == 1) { return SaveScalar(Prop, Prop.ContainerPtrToValuePtr<void>(Container), Dependencies); }
    TArray<FValue> Items;
    for (int32 Index = 0; Index < Prop.ArrayDim; ++Index)
    {
        auto Value = SaveScalar(Prop, Prop.ContainerPtrToValuePtr<void>(Container, Index), Dependencies);
        if (!Value) { return nullptr; }
        Items.Add(Value);
    }
    return MakeShared<FJsonValueArray>(Items);
}

bool ReadField(const FProperty& Prop, const FValue& Val, void* Container, FReadContext& Context, bool& bMissing);

bool ReadEnum(const UEnum& Enum, const FNumericProperty& Storage, const FValue& Val, void* Data)
{
    if (Val->Type != EJson::String || Val->AsString().Len() > 128) { return false; }
    const int64 Index = Enum.GetValueByNameString(Val->AsString(), EGetByNameFlags::CheckAuthoredName);
    if (Index == INDEX_NONE || Enum.GetNameStringByValue(Index).EndsWith(TEXT("_MAX"))) { return false; }
    Storage.SetIntPropertyValue(Data, Index);
    return true;
}

bool ReadScalar(const FProperty& Prop, const FValue& Val, void* Data, FReadContext& Context, bool& bMissing)
{
    if (!Val) { return false; }
    if (const auto* Bool = CastField<FBoolProperty>(&Prop))
    {
        if (Val->Type != EJson::Boolean) { return false; }
        Bool->SetPropertyValue(Data, Val->AsBool());
        return true;
    }
    if (const auto* Enum = CastField<FEnumProperty>(&Prop))
    {
        return ReadEnum(*Enum->GetEnum(), *Enum->GetUnderlyingProperty(), Val, Data);
    }
    if (const auto* Number = CastField<FNumericProperty>(&Prop))
    {
        if (const UEnum* Enum = Number->GetIntPropertyEnum()) { return ReadEnum(*Enum, *Number, Val, Data); }
        if (Val->Type != EJson::Number || !FMath::IsFinite(Val->AsNumber())) { return false; }
        const double Value = Val->AsNumber();
        if (Number->IsFloatingPoint())
        {
            if (CastField<FFloatProperty>(Number) && FMath::Abs(Value) > MAX_flt) { return false; }
            Number->SetFloatingPointPropertyValue(Data, Value);
        }
        else
        {
            if (FMath::Abs(Value) > 9007199254740991.0 || static_cast<double>(static_cast<int64>(Value)) != Value ||
                !Number->CanHoldValue(static_cast<int64>(Value))) { return false; }
            Number->SetIntPropertyValue(Data, static_cast<int64>(Value));
        }
        return true;
    }
    if (const auto* Object = CastField<FObjectPropertyBase>(&Prop))
    {
        UObject* Asset = nullptr;
        bool bUnavailable = false;
        if (!ReadAsset(Val, Object->PropertyClass, false, Context, Asset, bUnavailable)) { return false; }
        bMissing |= bUnavailable;
        if (Context.bResolve && !bUnavailable) { Object->SetObjectPropertyValue(Data, Asset); }
        return true;
    }
    if (const auto* Struct = CastField<FStructProperty>(&Prop))
    {
        if (Struct->Struct == FWeightedBlendables::StaticStruct())
        {
            if (Val->Type != EJson::Array || Val->AsArray().Num() > MaxBlendables) { return false; }
            TArray<FWeightedBlendable> Items;
            for (const FValue& Item : Val->AsArray())
            {
                if (!Item || Item->Type != EJson::Object) { return false; }
                const auto Entry = Item->AsObject();
                const auto* AssetValue = Entry->Values.Find(TEXT("asset"));
                const auto* Weight = Entry->Values.Find(TEXT("weight"));
                if (!AssetValue || !*AssetValue || !Weight || !*Weight || (*Weight)->Type != EJson::Number) { return false; }
                const double W = (*Weight)->AsNumber();
                if (!FMath::IsFinite(W) || FMath::Abs(W) > MAX_flt) { return false; }
                UObject* Asset = nullptr;
                bool bUnavailable = false;
                if (!ReadAsset(*AssetValue, UObject::StaticClass(), true, Context, Asset, bUnavailable)) { return false; }
                bMissing |= bUnavailable;
                Items.Emplace(static_cast<float>(W), Asset);
            }
            if (Context.bResolve && !bMissing) { static_cast<FWeightedBlendables*>(Data)->Array = MoveTemp(Items); }
            return true;
        }
        if (Val->Type != EJson::Object) { return false; }
        const FObject Obj = Val->AsObject();
        bool bAny = false;
        for (TFieldIterator<FProperty> Field(Struct->Struct); Field; ++Field)
        {
            if (Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated)) { continue; }
            const FValue Member = Obj->TryGetField(Field->GetName());
            if (!Member || !ReadField(**Field, Member, Data, Context, bMissing)) { return false; }
            bAny = true;
        }
        return bAny;
    }
    return false;
}

bool ReadField(const FProperty& Prop, const FValue& Val, void* Container, FReadContext& Context, bool& bMissing)
{
    if (!Val) { return false; }
    if (Prop.ArrayDim == 1)
    {
        return ReadScalar(Prop, Val, Prop.ContainerPtrToValuePtr<void>(Container), Context, bMissing);
    }
    if (Val->Type != EJson::Array || Val->AsArray().Num() != Prop.ArrayDim) { return false; }
    for (int32 Index = 0; Index < Prop.ArrayDim; ++Index)
    {
        if (!ReadScalar(Prop, Val->AsArray()[Index], Prop.ContainerPtrToValuePtr<void>(Container, Index), Context, bMissing)) { return false; }
    }
    return true;
}

bool ReadSettings(const FObject& Settings, FPostProcessSettings& Dest, FReadContext& Context, FText& Error)
{
    if (!Settings || Settings->Values.IsEmpty() || Settings->Values.Num() > 2048)
    {
        return Fail(Error, LOCTEXT("InvalidSettings", "The preset has no readable post-process settings."));
    }
    TSet<FString> Read;
    TArray<FString> PreserveOverrides;
    for (TFieldIterator<FProperty> Field(FPostProcessSettings::StaticStruct()); Field; ++Field)
    {
        if (!IsSetting(**Field)) { continue; }
        const FString Key = Field->GetName();
        const FValue Val = Settings->TryGetField(Key);
        if (!Val) { continue; }
        const bool bOverride = Key.StartsWith(TEXT("bOverride_"));
        if (!bOverride)
        {
            bool bMissing = false;
            if (!ReadField(**Field, Val, &Dest, Context, bMissing)) { return BadField(Error, Key); }
            if (bMissing) { PreserveOverrides.Add(TEXT("bOverride_") + Key); }
        }
        Read.Add(Key);
    }
    if (Read.IsEmpty()) { return Fail(Error, LOCTEXT("InvalidSettings", "The preset has no readable post-process settings.")); }
    for (TFieldIterator<FBoolProperty> Field(FPostProcessSettings::StaticStruct()); Field; ++Field)
    {
        const FString Key = Field->GetName();
        if (!Key.StartsWith(TEXT("bOverride_")) || !Read.Contains(Key)) { continue; }
        const FValue Val = Settings->TryGetField(Key);
        if (!Val || Val->Type != EJson::Boolean) { return BadField(Error, Key); }
        if (!PreserveOverrides.Contains(Key)) { Field->SetPropertyValue_InContainer(&Dest, Val->AsBool()); }
    }
    for (const auto& Pair : Settings->Values)
    {
        const FString Key{FStringView(Pair.Key)};
        if (!Read.Contains(Key)) { Context.Unknown.Add(Key); }
    }
    return true;
}

bool ReadCfg(const FPostProcessSettings& Source, FPreset& Result, FText& Error)
{
    Result.Settings = MakeShared<FJsonObject>();
    for (TFieldIterator<FProperty> Field(FPostProcessSettings::StaticStruct()); Field; ++Field)
    {
        if (!Codec::IsSetting(**Field)) { continue; }
        Codec::FValue Value = Codec::SaveField(**Field, &Source, Result.Dependencies);
        if (!Value)
        {
            return Codec::Fail(Error, FText::Format(LOCTEXT("CannotSaveField", "Cannot share {0}. Use a saved asset and finite settings."),
                FText::FromString(Field->GetName())));
        }
        Result.Settings->SetField(Field->GetName(), Value);
    }
    Result.Dependencies.Sort();
    return true;
}

bool WritePreset(const FPreset& Preset, const FObject& Settings, bool bDefaults, FString& OutJson, FText& Error)
{
    if (!Codec::ValidName(Preset.Name))
    {
        return Codec::Fail(Error, LOCTEXT("InvalidName", "Enter a preset name between 1 and 96 characters."));
    }
    if (!Settings)
    {
        return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset."));
    }
    auto Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("format"), Codec::FormatTag);
    Root->SetNumberField(TEXT("version"), Codec::FormatVersion);
    Root->SetStringField(TEXT("name"), Preset.Name);
    if (bDefaults) { Root->SetStringField(TEXT("base"), DefaultBaseTag); }
    Root->SetObjectField(TEXT("settings"), Settings);
    FString Json;
    auto Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
    if (!FJsonSerializer::Serialize(Root, Writer) || Json.Len() > MaxPresetChars)
    {
        return Codec::Fail(Error, LOCTEXT("SizeLimit", "The preset exceeds the supported size limit."));
    }
    OutJson = MoveTemp(Json);
    return true;
}
}

bool Capture(const FPostProcessSettings& Source, const FString& Name, FPreset& Out, FText& Error)
{
    FPreset Result;
    Result.Name = Name.TrimStartAndEnd();
    if (!Codec::ValidName(Result.Name)) { return Codec::Fail(Error, LOCTEXT("InvalidName", "Enter a preset name between 1 and 96 characters.")); }
    if (!Codec::ReadCfg(Source, Result, Error)) { return false; }
    Out = MoveTemp(Result);
    return true;
}

bool Encode(const FPreset& Preset, FString& OutJson, FText& Error)
{
    return Codec::WritePreset(Preset, Preset.Settings, false, OutJson, Error);
}

bool SameCfg(const FPreset& Left, const FPreset& Right)
{
    return Left.Settings && Right.Settings && Codec::SameObj(*Left.Settings, *Right.Settings);
}

bool PackShare(const FPreset& Preset, FString& OutJson, FText& Error)
{
    if (!Preset.Settings) { return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset.")); }

    FPreset Defaults;
    if (!Codec::ReadCfg(FPostProcessSettings(), Defaults, Error)) { return false; }

    for (const auto& Field : Defaults.Settings->Values)
    {
        if (!Preset.Settings->HasField(Field.Key)) { return Encode(Preset, OutJson, Error); }
    }
    auto Patch = MakeShared<FJsonObject>();
    for (const auto& Pair : Preset.Settings->Values)
    {
        const auto* Default = Defaults.Settings->Values.Find(Pair.Key);
        bool bActive = false;
        Preset.Settings->TryGetBoolField(TEXT("bOverride_") + FString(FStringView(Pair.Key)), bActive);
        if (bActive || !Default || !Codec::SameVal(**Default, *Pair.Value))
        {
            Patch->SetField(Pair.Key, Pair.Value);
        }
    }
    return Codec::WritePreset(Preset, Patch, true, OutJson, Error);
}

bool Decode(const FString& Json, FPreset& Out, FText& Error)
{
    if (!Codec::SafeJsonSize(Json)) { return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset.")); }
    Codec::FObject Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root)
    {
        return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset."));
    }
    const auto* Format = Root->Values.Find(TEXT("format"));
    const auto* Version = Root->Values.Find(TEXT("version"));
    const auto* Name = Root->Values.Find(TEXT("name"));
    const auto* Settings = Root->Values.Find(TEXT("settings"));
    if (!Format || (*Format)->Type != EJson::String || (*Format)->AsString() != Codec::FormatTag ||
        !Version || (*Version)->Type != EJson::Number || (*Version)->AsNumber() != Codec::FormatVersion ||
        !Name || (*Name)->Type != EJson::String || !Settings || (*Settings)->Type != EJson::Object)
    {
        return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset."));
    }
    FPreset Result;
    Result.Name = (*Name)->AsString().TrimStartAndEnd();
    if (!Codec::ValidName(Result.Name)) { return Codec::Fail(Error, LOCTEXT("InvalidName", "Enter a preset name between 1 and 96 characters.")); }
    const auto* Base = Root->Values.Find(TEXT("base"));
    if (Base)
    {
        if ((*Base)->Type != EJson::String || (*Base)->AsString() != Codec::DefaultBaseTag)
        {
            return Codec::Fail(Error, LOCTEXT("InvalidPreset", "This is not a supported post-process preset."));
        }
        if (!Codec::ReadCfg(FPostProcessSettings(), Result, Error)) { return false; }
        for (const auto& Pair : (*Settings)->AsObject()->Values)
        {
            Result.Settings->SetField(Pair.Key, Pair.Value);
        }
    }
    else { Result.Settings = (*Settings)->AsObject(); }
    Codec::FReadContext Context;
    FPostProcessSettings Scratch;
    if (!Codec::ReadSettings(Result.Settings, Scratch, Context, Error)) { return false; }
    Context.Dependencies.Sort();
    Result.Dependencies = MoveTemp(Context.Dependencies);
    Out = MoveTemp(Result);
    return true;
}

bool Apply(const FPreset& Preset, FPostProcessSettings& InOut, TArray<FString>& MissingAssets, TArray<FString>& UnknownFields, FText& Error)
{
    FPostProcessSettings Result = InOut;
    Codec::FReadContext Context;
    Context.bResolve = true;
    if (!Codec::ReadSettings(Preset.Settings, Result, Context, Error)) { return false; }
    InOut = MoveTemp(Result);
    MissingAssets = MoveTemp(Context.Missing);
    UnknownFields = MoveTemp(Context.Unknown);
    return true;
}
}
#undef LOCTEXT_NAMESPACE
