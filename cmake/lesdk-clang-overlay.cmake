# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
function(lesdk_make_clang_overlay sdk_src_dir overlay_dir)
  set(src "${sdk_src_dir}/LESDK/Common/TArray.hpp")
  set(dst "${overlay_dir}/LESDK/Common/TArray.hpp")
  file(READ "${src}" text)

  set(replacements
    "TArrayView() : TArrayBase{} {}"
    "TArrayView() : TArrayBase<T, false>{} {}"
    "TArrayView(std::initializer_list<value_type> const List) : TArrayBase{ List } {}"
    "TArrayView(std::initializer_list<value_type> const List) : TArrayBase<T, false>{ List } {}"
    "TArray() : TArrayBase{} {}"
    "TArray() : TArrayBase<T, true>{} {}"
    "TArray(std::initializer_list<value_type> const List) : TArrayBase{ List } {}"
    "TArray(std::initializer_list<value_type> const List) : TArrayBase<T, true>{ List } {}"
    "TArray<T>::TArray(size_type const Capacity)\n    : TArrayBase{}"
    "TArray<T>::TArray(size_type const Capacity)\n    : TArrayBase<T, true>{}"
    "TArray<T>::TArray(size_type const Count, const_reference Value)\n    : TArrayBase{}"
    "TArray<T>::TArray(size_type const Count, const_reference Value)\n    : TArrayBase<T, true>{}"
    "std::move(OldData, OldData + MoveCount, Allocated)"
    "std::uninitialized_move(OldData, OldData + MoveCount, Allocated)"
    "std::copy(OldData, OldData + MoveCount, Allocated)"
    "std::uninitialized_copy(OldData, OldData + MoveCount, Allocated)"
    "(&this->operator(Index))->~T()"
    "std::destroy_at(Data + Index)"
    "template<TArrayElement T> friend class TArray"
    "template<TArrayElement U> friend class TArray"
    "std::fill_n(Inserted, Count, Value)"
    "std::uninitialized_fill_n(Inserted, Count, Value)"
    "std::copy(First, Last, Inserted)"
    "std::uninitialized_copy(First, Last, Inserted)"
    "Data = DoRealloc(Data, CurrentCapacity, Capacity)"
    "Data = DoRealloc(Data, CountItems /* ME-Coop overlay: the elements, not the capacity */, Capacity)"
    "Data = DoRealloc(Data, CountMax, CountItems)"
    "Data = DoRealloc(Data, CountItems /* ME-Coop overlay: the elements, not the capacity */, CountItems)"
    "LESDK_CHECK(OldCount != 0, \"\")"
    "LESDK_CHECK(OldCount <= NewCount, \"\")")

  list(LENGTH replacements n)
  math(EXPR last "${n} - 1")
  foreach(i RANGE 0 ${last} 2)
    math(EXPR j "${i} + 1")
    list(GET replacements ${i} from)
    list(GET replacements ${j} to)
    lesdk_overlay_replace(text "${src}" "${from}" "${to}")
  endforeach()

  lesdk_overlay_replace(text "${src}" [==[
    auto const OrigCount = CountItems;
    CountItems += AddedCount;
    this->Reserve(CountItems);
    return OrigCount;]==] [==[
    auto const OrigCount = CountItems;
    // ME-Coop overlay: grown before the new slots are counted, as Reserve moves the counted elements only.
    this->Reserve(CountItems + AddedCount);
    CountItems += AddedCount;
    return OrigCount;]==])
  lesdk_overlay_replace(text "${src}" [==[
        if constexpr (std::movable<value_type>) {
            if (Count >= MoveCount) {
                std::move(MoveBegin, MoveBegin + MoveCount, MoveBegin + Count);
            } else {
                std::move_backward(MoveBegin, MoveBegin + MoveCount, MoveBegin + Count + MoveCount);
            }
        } else {
            if (Count >= MoveCount) {
                std::copy(MoveBegin, MoveBegin + MoveCount, MoveBegin + Count);
            } else {
                std::copy_backward(MoveBegin, MoveBegin + MoveCount, MoveBegin + Count + MoveCount);
            }
        }]==] [==[
        // ME-Coop overlay: from the back, each element constructed Count slots higher and destroyed in its old slot,
        // so no slot past the old end is assigned to and [Offset, Offset + Count) is left uninitialized for the caller.
        // Not for a Count of 0 (an element onto itself; the checks above compile out in a release build).
        for (pointer From = MoveBegin + MoveCount; Count != 0 && From != MoveBegin;) {
            --From;
            if constexpr (std::is_move_constructible_v<value_type>) {
                std::construct_at(From + Count, std::move(*From));
            } else {
                std::construct_at(From + Count, *From);
            }
            std::destroy_at(From);
        }]==])
  lesdk_overlay_replace(text "${src}" [==[
        if (CountItems != Offset + Count) {
            std::move(Data + Offset + Count, Data + Offset + CountItems, Data + Offset);
        }]==] [==[
        // ME-Coop overlay: [Offset, Offset + Count) is destroyed already (Erase). Each element after it, up to the end
        // (Data + CountItems), constructed Count slots lower and destroyed in its old slot: the last Count end uninitialized.
        // Not for a Count of 0 (an element onto itself; the checks above compile out in a release build).
        for (pointer From = Data + Offset + Count; Count != 0 && From != Data + CountItems; ++From) {
            if constexpr (std::is_move_constructible_v<value_type>) {
                std::construct_at(From - Count, std::move(*From));
            } else {
                std::construct_at(From - Count, *From);
            }
            std::destroy_at(From);
        }]==])

  file(CONFIGURE OUTPUT "${dst}" CONTENT "${text}" @ONLY NEWLINE_STYLE UNIX)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")

  set(src "${sdk_src_dir}/LESDK/LE1/Engine_classes.hpp")
  set(dst "${overlay_dir}/LESDK/LE1/Engine_classes.hpp")
  file(READ "${src}" text)
  set(filler "UnknownData00[ 0xF ];                             \t\t// 0x06C1 (0x000F) MISSED OFFSET")
  set(vstate "\tstruct FVehicleState                               VState;")
  foreach(from IN ITEMS "${filler}" "${vstate}")
    string(FIND "${text}" "${from}" pos)
    if(pos EQUAL -1)
      message(FATAL_ERROR "LExSDKv2 overlay: SVehicle's layout pattern not found in ${src} (upstream changed?):\n${from}")
    endif()
  endforeach()
  string(REPLACE "${filler}" "UnknownData00[ 0xC ];                             \t\t// 0x06C4 (0x000C) the game's 0x06C1, after the compiled Vehicle" text "${text}")
  string(REPLACE "${vstate}" "${vstate}\n\tunsigned char                                      MECoopVStatePadding[0xC];" text "${text}")
  lesdk_overlay_write("${dst}" "${text}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")

  set(src "${sdk_src_dir}/LESDK/LE1/Engine_structs.hpp")
  set(dst "${overlay_dir}/LESDK/LE1/Engine_structs.hpp")
  file(READ "${src}" text)
  set(newdata "\tunsigned char                                      bNewData;                                         \t\t// 0x0038 (0x0001) [0x0000000000000000]              \n};")
  string(FIND "${text}" "${newdata}" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "LExSDKv2 overlay: FRigidBodyState's layout pattern not found in ${src} (upstream changed?):\n${newdata}")
  endif()
  string(REPLACE "${newdata}" "\tunsigned char                                      bNewData;                                         \t\t// 0x0038 (0x0001) [0x0000000000000000]              \n\tunsigned char                                      MECoopTailPadding[0x7];\t\t// 0x0039 (0x0007) the game's 16-byte aligned tail\n};" text "${text}")
  lesdk_overlay_write("${dst}" "${text}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
endfunction()

function(lesdk_overlay_write dst text)
  if(EXISTS "${dst}")
    file(READ "${dst}" old)
    if(old STREQUAL text)
      return()
    endif()
  endif()
  file(WRITE "${dst}" "${text}")
endfunction()

function(lesdk_overlay_replace var src from to)
  string(FIND "${${var}}" "${from}" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "LExSDKv2 overlay: pattern not found in ${src} (upstream changed?):\n${from}")
  endif()
  string(FIND "${${var}}" "${from}" last REVERSE)
  if(NOT last EQUAL pos)
    message(FATAL_ERROR "LExSDKv2 overlay: pattern found more than once in ${src} (upstream changed?):\n${from}")
  endif()
  string(REPLACE "${from}" "${to}" out "${${var}}")
  set(${var} "${out}" PARENT_SCOPE)
endfunction()
