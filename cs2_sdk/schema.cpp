/**
 * =============================================================================
 * CS2Fixes
 * Copyright (C) 2023-2025 Source2ZE
 * =============================================================================
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License, version 3.0, as published by the
 * Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <map>
#include "schema.h"

#include "../utils/plat.h"
#include "schemasystem/schemasystem.h"

#include "tier0/memdbgon.h"

using SchemaKeyValueMap_t = std::map<uint32_t, SchemaKey>;
using SchemaTableMap_t = std::map<uint32_t, SchemaKeyValueMap_t>;


static bool IsFieldNetworked(SchemaClassFieldData_t& field)
{
    for (int i = 0; i < field.m_nNumMetadata; i++)
    {
        static auto networkEnabled = hash_32_fnv1a_const("MNetworkEnable");
        if (networkEnabled == hash_32_fnv1a_const(field.m_pMetadata[i].m_pName))
            return true;
    }

    return false;
}

static bool InitSchemaFieldsForClass(SchemaTableMap_t& tableMap, const char* className, uint32_t classKey)
{
	CSchemaSystemTypeScope* pType = g_pSchemaSystem->FindTypeScopeForModule(MODULE_PREFIX "server" MODULE_EXT);

	if (!pType)
		return false;

	SchemaClassInfoData_t* pClassInfo = pType->FindDeclaredClass(className).Get();

	if (!pClassInfo)
	{
		return false;
	}

	short fieldsSize = pClassInfo->m_nNumFields;
	SchemaClassFieldData_t* pFields = pClassInfo->m_pFields;

	SchemaKeyValueMap_t &keyValueMap = tableMap.insert(std::make_pair(classKey, SchemaKeyValueMap_t())).first->second;

	for (int i = 0; i < fieldsSize; ++i)
	{
		SchemaClassFieldData_t& field = pFields[i];

#ifdef _DEBUG
		Msg("%s::%s found at -> 0x%X - %p\n", className, field.m_pName, field.m_nSingleInheritanceOffset, static_cast<void*>(&field));
#endif

		std::pair<uint32_t, SchemaKey> keyValuePair;
		keyValuePair.first = hash_32_fnv1a_const(field.m_pName);
		keyValuePair.second.offset = field.m_nSingleInheritanceOffset;
		keyValuePair.second.networked = IsFieldNetworked(field);

		keyValueMap.insert(keyValuePair);
	}

	return true;
}

int16_t schema::FindChainOffset(const char* className)
{
	CSchemaSystemTypeScope* pType = g_pSchemaSystem->FindTypeScopeForModule(MODULE_PREFIX "server" MODULE_EXT);

	if (!pType)
		return false;

	SchemaClassInfoData_t* pClassInfo = pType->FindDeclaredClass(className).Get();

	do
	{
		SchemaClassFieldData_t* pFields = pClassInfo->m_pFields;
		short fieldsSize = pClassInfo->m_nNumFields;
		for (int i = 0; i < fieldsSize; ++i)
		{
			SchemaClassFieldData_t& field = pFields[i];

			if (V_strcmp(field.m_pName, "__m_pChainEntity") == 0)
				return field.m_nSingleInheritanceOffset;
		}
	} while ((pClassInfo = pClassInfo->m_pBaseClasses ? pClassInfo->m_pBaseClasses->m_pClass : nullptr) != nullptr);

	return 0;
}

std::optional<SchemaKey> schema::TryGetOffset(const char* className, uint32_t classKey, uint32_t memberKey)
{
    static SchemaTableMap_t schemaTableMap;
    auto table = schemaTableMap.find(classKey);
    if (table == schemaTableMap.end())
    {
        if (!InitSchemaFieldsForClass(schemaTableMap, className, classKey))
            return std::nullopt;
        table = schemaTableMap.find(classKey);
    }

    const auto member = table->second.find(memberKey);
    if (member == table->second.end()) return std::nullopt;
    return member->second;
}

SchemaKey schema::GetOffset(const char* className, uint32_t classKey, const char* memberName, uint32_t memberKey)
{
    if (auto key = TryGetOffset(className, classKey, memberKey)) return *key;
    Warning("schema::GetOffset(): '%s' was not found in '%s'!\n", memberName, className);
    return {0, 0};
}
