#include "core/backend/FiberPool.hpp"
#include "core/frontend/widgets/imgui_bitfield.hpp"
#include "game/backend/AnticheatBypass.hpp"
#include "game/gta/Natives.hpp"
#include "game/gta/Stats.hpp"
#include "game/pointers/Pointers.hpp"
#include "StatEditor.hpp"
#include "types/stats/CStatsMgr.hpp"
#include <charconv>

namespace YimMenu::Submenus
{
	struct StatInfo
	{
		std::string m_Name;
		std::uint32_t m_NameHash = 0;
		bool m_Normalized = false;
		sStatData* m_Data = nullptr;

		bool IsValid() const
		{
			return m_Data != nullptr;
		}
	};

	struct PackedStatInfo
	{
		int m_Index;
		bool m_IsBoolStat;
		bool m_IsValid;

		bool IsValid() const
		{
			return m_IsValid;
		}
	};

	union StatValue {
		float m_AsFloat[3];
		int m_AsInt;
		bool m_AsBool;
		std::uint64_t m_AsU64;
		char m_AsString[21];
		Date m_Date;
	};

	// https://stackoverflow.com/questions/66897068/can-trim-of-a-string-be-done-inplace-with-c20-ranges
	static std::string_view TrimString(std::string_view string)
	{
		return std::string_view{
		    std::ranges::find_if_not(
		        string,
		        [](auto c) {
			        return std::isspace(c);
		        }),
		    std::ranges::find_if_not(
		        string | std::views::reverse,
		        [](auto c) {
			        return std::isspace(c);
		        }).base()};
	}

	static StatInfo GetStatInfo(std::string_view name_str)
	{
		StatInfo name{};
		auto len = name_str.length();

		// not sure why people do this
		if (len > 1 && name_str[0] == '$')
		{
			auto it = name_str.begin();
			std::advance(it, 1);
			name_str = std::string_view{it, name_str.end()};
			len--;
			name.m_Normalized = true;
		}

		name.m_Name = name_str;

		if (len > 3 && tolower(name_str[0]) == 'm' && tolower(name_str[1]) == 'p' && tolower(name_str[2]) == 'x')
		{
			if (auto last_char = Pointers.StatsMgr->GetStat("MPPLY_LAST_MP_CHAR"_J))
			{
				name.m_Name[2] = '0' + last_char->GetInt();
				name.m_Normalized = true;
			}
		}

		name.m_NameHash = Joaat(name.m_Name);
		name.m_Data = Pointers.StatsMgr->GetStat(name.m_NameHash);

		if (name.m_Data == nullptr && len > 3 && (tolower(name_str[0]) != 'm' || tolower(name_str[1]) != 'p' || !(tolower(name_str[2]) == '0' || tolower(name_str[2]) == '1')))
		{
			// stat names without a character prefix
			auto last_char = Pointers.StatsMgr->GetStat("MPPLY_LAST_MP_CHAR"_J);
			auto char_index = last_char ? last_char->GetInt() : 0;
			auto char_prefix = char_index == 0 ? "MP0_" : "MP1_";
			auto new_hash = Joaat(char_prefix + name.m_Name);
			auto new_stat = Pointers.StatsMgr->GetStat(new_hash);

			if (new_stat)
			{
				name.m_Name = char_prefix + name.m_Name;
				name.m_NameHash = new_hash;
				name.m_Data = new_stat;
				name.m_Normalized = true;
			}
		}

		return name;
	}

	static void ReadStat(std::uint32_t hash,StatValue& value, sStatData* data)
	{
		memset(&value, 0, sizeof(StatValue));

		switch (data->GetType())
		{
		case sStatData::Type::_BOOL:
			value.m_AsBool = data->GetBool();
			return;
		case sStatData::Type::FLOAT:
			value.m_AsFloat[0] = data->GetFloat();
			return;
		case sStatData::Type::INT:
		case sStatData::Type::UINT32:
		case sStatData::Type::UINT16:
		case sStatData::Type::UINT8:
			value.m_AsInt = data->GetInt();
			return;
		case sStatData::Type::INT64:
			value.m_AsU64 = data->GetInt64();
			return;
		case sStatData::Type::UINT64:
		case sStatData::Type::PACKED:
			value.m_AsU64 = data->GetUInt64();
			return;
		case sStatData::Type::STRING:
			strncpy(value.m_AsString, data->GetString(), sizeof(value.m_AsString));
			return;
		case sStatData::Type::POS:
			STATS::STAT_GET_POS(hash, &value.m_AsFloat[0], &value.m_AsFloat[1], &value.m_AsFloat[2], true);
			return;
		case sStatData::Type::DATE:
			STATS::STAT_GET_DATE(hash, &value.m_Date, sizeof(Date) / 8, true);
			return;
		case sStatData::Type::USERID:
		{
			char user_id[21]{};
			data->GetUserID(user_id, sizeof(user_id));
			value.m_AsU64 = std::strtoull(user_id, nullptr, 10);
			return;
		}
		case sStatData::Type::PROFILE_SETTING:
		case sStatData::Type::TEXTLABEL:
		default:
			return; // data type not supported
		}
	}

	static void WriteStat(std::uint32_t hash, StatValue& value, sStatData* data)
	{
		switch (data->GetType())
		{
		case sStatData::Type::_BOOL:
			STATS::STAT_SET_BOOL(hash, value.m_AsBool, true);
			return;
		case sStatData::Type::FLOAT:
			STATS::STAT_SET_FLOAT(hash, value.m_AsFloat[0], true);
			return;
		case sStatData::Type::INT:
		case sStatData::Type::UINT32:
		case sStatData::Type::UINT16:
		case sStatData::Type::UINT8:
			STATS::STAT_SET_INT(hash, value.m_AsInt, true);
			return;
		case sStatData::Type::INT64:			
			data->SetInt64(value.m_AsU64 - 1);
			STATS::STAT_INCREMENT(hash, static_cast<float>(1));
			return;
		case sStatData::Type::UINT64:
			//Stats::SetMaskedAll(hash, value.m_AsU64);
			//This code is simpler
			//After writing, restarting will restore the data
			data->SetUInt64(value.m_AsU64 - 1);
			//You need to use STATS::STAT_INCREMENT to save the data on the server.
			STATS::STAT_INCREMENT(hash, static_cast<float>(1));
			return;
		case sStatData::Type::STRING:
			STATS::STAT_SET_STRING(hash, value.m_AsString, true);
			return;
		case sStatData::Type::USERID:
		{
			std::string user_id = std::to_string(value.m_AsU64);
			STATS::STAT_SET_USER_ID(hash, user_id.c_str(), true);
			//data->SetUserID(value.m_AsString);
			return;
		}
		case sStatData::Type::PACKED:
			/*data->SetUInt64(value.m_AsU64 - 1);
			Packed data can't be written using STATS::STAT_INCREMENT
			STATS::STAT_INCREMENT(hash, static_cast<float>(1));*/
			Stats::SetMaskedAll(hash, value.m_AsU64);
			return;
		case sStatData::Type::POS:
			STATS::STAT_SET_POS(hash, value.m_AsFloat[0], value.m_AsFloat[1], value.m_AsFloat[2], true);
			return;
		case sStatData::Type::DATE:
			STATS::STAT_SET_DATE(hash, &value.m_Date, sizeof(Date) / 8, true);
			return;
		case sStatData::Type::PROFILE_SETTING:
		case sStatData::Type::TEXTLABEL:
		default:
			return; // data type not supported
		}
	}

	static bool CheckDate(Date date)
	{
		int &year = date.Year, &Month = date.Month, &day = date.Day, &Hour = date.Hour, &Minute = date.Minute, &Second = date.Second, &Mil = date.Millisecond;

		int checkfeb = 30 + ((Month % 2) + (Month >= 8)) % 2;
		checkfeb = checkfeb - (2 * (Month == 2));
		checkfeb = checkfeb + ((Month == 2) && ((year % 100) && (year % 4 == 0) || (year % 400 == 0)));

		if (year >= 0 && day >= 0 && day <= checkfeb && Month >= 0 && Month <= 12 && Hour >= 0 && Hour < 24 && Minute >= 0 && Minute < 60 && Second >= 0 && Second < 60 && Mil >= 0 && Mil < 1000)
			return true;

		return false;
	}

	// TODO: don't call std::string_view::data()
	static void WriteStatWithStringValue(std::uint32_t hash, std::string_view value, sStatData* data)
	{
		switch (data->GetType())
		{
		case sStatData::Type::_BOOL:
		{
			bool _bool = false;
			std::string as_string(value);
			std::transform(as_string.begin(), as_string.end(), as_string.begin(), [](char c) {
				return tolower(c);
			});

			if (as_string != "false" && as_string != "0")
			{
				_bool = true;
			}

			STATS::STAT_SET_BOOL(hash, _bool, true);
			return;
		}
		case sStatData::Type::FLOAT:
		{
			auto _float = std::strtof(value.data(), nullptr);
			STATS::STAT_SET_FLOAT(hash, _float, true);
			return;
		}
		case sStatData::Type::INT:
		case sStatData::Type::UINT32:
		case sStatData::Type::UINT16:
		case sStatData::Type::UINT8:
		{
			auto _int = std::strtol(value.data(), nullptr, 10);
			STATS::STAT_SET_INT(hash, _int, true);
			return;
		}
		case sStatData::Type::INT64:
		{
			auto int64_ = std::strtoll(value.data(), nullptr, 10);
			data->SetInt64(int64_-1);
			STATS::STAT_INCREMENT(hash, static_cast<float>(1));
			return;
		}
		case sStatData::Type::UINT64:
		{
			auto uint64_ = std::strtoull(value.data(), nullptr, 10);
			data->SetUInt64(uint64_ - 1);
			STATS::STAT_INCREMENT(hash, static_cast<float>(1));
			return;
		}
		case sStatData::Type::STRING:
			STATS::STAT_SET_STRING(hash, value.data(), true);
			return;
		case sStatData::Type::PACKED:
		{
			auto uint64_ = std::strtoull(value.data(), nullptr, 10);
			Stats::SetMaskedAll(hash, uint64_);
			return;
		}
		case sStatData::Type::USERID:
			if (value.find_first_not_of("0123456789") == std::string::npos && !value.empty())
				STATS::STAT_SET_USER_ID(hash, value.data(), true);
			return;
		case sStatData::Type::DATE:
		{
			std::stringstream ss(value.data());
			std::string token;
			std::vector<int> date;
			date.reserve(7);

			while (std::getline(ss, token, ','))
			{
				uint32_t date_token = 0;
				auto [ptr, ec] = std::from_chars(token.c_str(), token.c_str() + token.size(), date_token);
				if (ec != std::errc())
					return;

				date.emplace_back(date_token);
			}

			if (date.size() == 7)
			{
				Date temp{
				    date[0], // Year
				    date[1], // Month
				    date[2], // Day
				    date[3], // Hour
				    date[4], // Minute
				    date[5], // Second
				    date[6]  // Millisecond
				};
				if (CheckDate(temp))
				{
					STATS::STAT_SET_DATE(hash, &temp, sizeof(Date) / 8, true);
				}
			}
			return;
		}
		case sStatData::Type::POS:
		{
			std::stringstream ss(value.data());
			std::string token;
			std::vector<float> pos;
			pos.reserve(3);

			while (std::getline(ss, token, ','))
			{
				float pos_token = 0.0f;
				auto [ptr, ec] = std::from_chars(token.c_str(), token.c_str() + token.size(), pos_token);
				if (ec != std::errc())
					return;

				pos.emplace_back(pos_token);
			}
			if (pos.size() == 3)
			{
				STATS::STAT_SET_POS(hash, pos[0], pos[1], pos[2], true);
			}
			return;
		}

		default:
			return; // data type not supported
		}
	}

	static bool RenderStatEditor(StatValue& value, sStatData* data)
	{
		ImGui::SetNextItemWidth(150.f);
		switch (data->GetType())
		{
		case sStatData::Type::_BOOL:
			return ImGui::Checkbox("Value", &value.m_AsBool);
		case sStatData::Type::FLOAT:
			return ImGui::InputFloat("Value", &value.m_AsFloat[0]);
		case sStatData::Type::INT:
			return ImGui::InputInt("Value", &value.m_AsInt);
		case sStatData::Type::UINT32:
			return ImGui::InputScalar("Value", ImGuiDataType_U32, &value.m_AsInt);
		case sStatData::Type::UINT16:
			return ImGui::InputScalar("Value", ImGuiDataType_U16, &value.m_AsInt);
		case sStatData::Type::UINT8:
			return ImGui::InputScalar("Value", ImGuiDataType_U8, &value.m_AsInt);
		case sStatData::Type::INT64:
			return ImGui::InputScalar("Value", ImGuiDataType_S64, &value.m_AsU64);
		case sStatData::Type::UINT64:
		case sStatData::Type::USERID:
			return ImGui::InputScalar("Value", ImGuiDataType_U64, &value.m_AsU64);
		case sStatData::Type::STRING:
			return ImGui::InputText("Value", value.m_AsString, sizeof(value.m_AsString));
		case sStatData::Type::PACKED:
			return ImGui::Bitfield("Value", &value.m_AsU64);
		case sStatData::Type::POS:
			ImGui::PushItemWidth(50.0f);
			ImGui::InputFloat("X", &value.m_AsFloat[0]);
			ImGui::SameLine();
			ImGui::InputFloat("Y", &value.m_AsFloat[1]);
			ImGui::SameLine();
			ImGui::InputFloat("Z", &value.m_AsFloat[2]);
			ImGui::PopItemWidth();
			return true;
		case sStatData::Type::DATE:
		{
			ImGui::PushItemWidth(60.0f);
			ImGui::InputScalar("Year", ImGuiDataType_U32, &value.m_Date.Year);
			ImGui::SameLine();
			ImGui::PopItemWidth();
			ImGui::PushItemWidth(50.0f);
			ImGui::InputScalar("Month", ImGuiDataType_U32, &value.m_Date.Month);
			ImGui::SameLine();
			ImGui::InputScalar("Day", ImGuiDataType_U32, &value.m_Date.Day);
			ImGui::SameLine();
			ImGui::InputScalar("Hour", ImGuiDataType_U32, &value.m_Date.Hour);
			ImGui::SameLine();
			ImGui::InputScalar("Minute", ImGuiDataType_U32, &value.m_Date.Minute);
			ImGui::SameLine();
			ImGui::InputScalar("Second", ImGuiDataType_U32, &value.m_Date.Second);
			ImGui::SameLine();
			ImGui::InputScalar("Millisecond", ImGuiDataType_U32, &value.m_Date.Millisecond);
			ImGui::PopItemWidth();
			if (CheckDate(value.m_Date))
				return true;
			else
			{
				ImGui::TextColored(ImVec4(0.957f, 0.643f, 0.376f, 1.00f), "The entered date or time is invalid, please recheck the input data.");
				return false;
			}
		}
		case sStatData::Type::PROFILE_SETTING:
		case sStatData::Type::TEXTLABEL:
		default:
			ImGui::BeginDisabled();
			ImGui::Text("Data type not supported");
			ImGui::EndDisabled();
			return false; // data type not supported
		}
	}

	static PackedStatInfo GetPackedStatInfo(int index)
	{
		PackedStatInfo info{};
		int row;
		bool unk;

		info.m_Index = index;
		Pointers.GetPackedStatData(index, &row, &info.m_IsBoolStat, &unk);

		if (row != 0 || index <= 191)
			info.m_IsValid = true;

		return info;
	}

	static void ReadPackedStat(StatValue& value, const PackedStatInfo& info)
	{
		if (info.m_IsBoolStat)
			value.m_AsBool = STATS::GET_PACKED_STAT_BOOL_CODE(info.m_Index, -1);
		else
			value.m_AsInt = STATS::GET_PACKED_STAT_INT_CODE(info.m_Index, -1);
	}

	static void WritePackedStat(const StatValue& value, const PackedStatInfo& info)
	{
		if (info.m_IsBoolStat)
			STATS::SET_PACKED_STAT_BOOL_CODE(info.m_Index, value.m_AsBool, -1);
		else
			STATS::SET_PACKED_STAT_INT_CODE(info.m_Index, value.m_AsInt, -1);
	}

	static void WritePackedStatRange(int start, int end, int value)
	{
		for (int i = start; i <= end; i++)
		{
			auto info = GetPackedStatInfo(i);
			if (!info.m_IsValid)
				break; // the rest are probably not valid, either

			if (info.m_IsBoolStat)
				STATS::SET_PACKED_STAT_BOOL_CODE(info.m_Index, static_cast<bool>(value), -1);
		}
	}

	static bool RenderPackedStatEditor(StatValue& value, const PackedStatInfo& info)
	{
		ImGui::SetNextItemWidth(150.f);
		if (info.m_IsBoolStat)
			return ImGui::Checkbox("Value##packed", &value.m_AsBool);
		else
			return ImGui::InputScalar("Value##packed", ImGuiDataType_U8, &value.m_AsInt);
	}

	std::shared_ptr<Category> BuildStatEditorMenu()
	{
		auto menu = std::make_shared<Category>("Stat Editor");
		auto normal = std::make_shared<Group>("Regular");
		auto all_stats = std::make_shared<Group>("All Stats");
		auto money_rp = std::make_shared<Group>("Money & RP");
		auto character = std::make_shared<Group>("Character Skills");
		auto packed = std::make_shared<Group>("Packed");
		auto packed_range = std::make_shared<Group>("Packed Range");
		auto from_clipboard = std::make_shared<Group>("From Clipboard");

		normal->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			static StatInfo current_info;
			static char stat_buf[48]{};
			static StatValue value{};

			ImGui::SetNextItemWidth(300.f);
			if (ImGui::InputText("Name", stat_buf, sizeof(stat_buf)))
			{
				current_info = GetStatInfo(stat_buf);
				if (current_info.IsValid())
					ReadStat(current_info.m_NameHash,value, current_info.m_Data);
			}

			if (!current_info.IsValid())
				return ImGui::TextDisabled("Stat not found");
			else if (current_info.m_Normalized)
			{
				ImGui::Text("Normalized name to: %s", current_info.m_Name.data());
			}

			bool can_edit = RenderStatEditor(value, current_info.m_Data);

			if (can_edit)
				can_edit = !current_info.m_Data->IsControlledByNetshop();			

			if (ImGui::Button("Refresh"))
				ReadStat(current_info.m_NameHash,value, current_info.m_Data);
			ImGui::SameLine();
			ImGui::BeginDisabled(!can_edit);
			if (ImGui::Button("Write"))
				FiberPool::Push([] {
					WriteStat(current_info.m_NameHash, value, current_info.m_Data);
				});
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				FiberPool::Push([] {
					WriteStat(current_info.m_NameHash, value, current_info.m_Data);
				});
			if (!can_edit && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("This stat should not be edited by the client. Right-click to force the write anyway");
			ImGui::EndDisabled();
		}));

		all_stats->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			static char filter[16]{};
			static int page = 0;
			static std::uint32_t selected_hash{};
			static bool has_selection = false;
			static StatValue value{};
			constexpr int page_size = 24;

			ImGui::TextDisabled("All registered stat hashes are listed here; use Regular to edit a stat by name.");
			ImGui::SetNextItemWidth(220.f);
			if (ImGui::InputText("Filter hash", filter, sizeof(filter)))
				page = 0;

			std::string filter_text(filter);
			std::ranges::transform(filter_text, filter_text.begin(), [](unsigned char c) {
				return static_cast<char>(std::toupper(c));
			});
			if (filter_text.starts_with("0X"))
				filter_text.erase(0, 2);

			int matches = 0;
			for (const auto& stat : Pointers.StatsMgr->m_Stats)
			{
				auto hash_text = std::format("{:08X}", stat.m_Hash);
				if (!filter_text.empty() && hash_text.find(filter_text) == std::string::npos)
					continue;

				if (matches >= page * page_size && matches < (page + 1) * page_size)
				{
					auto data = stat.m_Data;
					auto label = std::format("0x{}  [{}]##stat_{:08X}", hash_text, data ? data->GetTypeString() : "Unknown", stat.m_Hash);
					if (ImGui::Selectable(label.c_str(), has_selection && selected_hash == stat.m_Hash))
					{
						selected_hash = stat.m_Hash;
						has_selection = true;
						if (data)
							ReadStat(selected_hash, value, data);
					}
				}
				++matches;
			}

			ImGui::Text("Showing %d-%d of %d matching stats", matches == 0 ? 0 : page * page_size + 1, std::min((page + 1) * page_size, matches), matches);
			ImGui::BeginDisabled(page == 0);
			if (ImGui::Button("Previous##stat_page"))
				--page;
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled((page + 1) * page_size >= matches);
			if (ImGui::Button("Next##stat_page"))
				++page;
			ImGui::EndDisabled();

			if (!has_selection)
				return ImGui::TextDisabled("Select a stat hash to inspect or edit it");

			auto data = Pointers.StatsMgr->GetStat(selected_hash);
			if (!data)
			{
				has_selection = false;
				return ImGui::TextDisabled("Selected stat is no longer available");
			}

			ImGui::Separator();
			ImGui::Text("Selected stat: 0x%08X (%s)", selected_hash, data->GetTypeString());
			bool can_edit = RenderStatEditor(value, data) && !data->IsControlledByNetshop();
			if (ImGui::Button("Refresh##all_stats"))
				ReadStat(selected_hash, value, data);
			ImGui::SameLine();
			ImGui::BeginDisabled(!can_edit);
			auto write_selected = [hash = selected_hash, stat_value = value] mutable {
				if (auto stat_data = Pointers.StatsMgr->GetStat(hash))
					WriteStat(hash, stat_value, stat_data);
			};
			if (ImGui::Button("Write##all_stats"))
			{
				FiberPool::Push(write_selected);
			}
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				FiberPool::Push(write_selected);
			if (!can_edit && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("This stat should not be edited by the client. Right-click to force the write anyway");
			ImGui::EndDisabled();
		}));

		money_rp->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			struct EditableIntStat
			{
				const char* m_Label;
				const char* m_Name;
				int m_Value;
			};
			static EditableIntStat stats[] = {
				{"Wallet", "MPX_WALLET_BALANCE", 0},
				{"Bank", "MPX_BANK_BALANCE", 0},
				{"RP", "MPX_CHAR_XP", 0},
			};

			for (auto& stat : stats)
			{
				auto info = GetStatInfo(stat.m_Name);
				if (!info.IsValid() || (info.m_Data->GetType() != sStatData::Type::INT && info.m_Data->GetType() != sStatData::Type::UINT32))
				{
					ImGui::TextDisabled("%s stat unavailable or unsupported", stat.m_Label);
					continue;
				}

				ImGui::SetNextItemWidth(180.f);
				ImGui::InputInt(stat.m_Label, &stat.m_Value);
				ImGui::SameLine();
				if (ImGui::SmallButton(std::format("Refresh##{}", stat.m_Label).c_str()))
					stat.m_Value = info.m_Data->GetInt();
				ImGui::SameLine();
				ImGui::BeginDisabled(info.m_Data->IsControlledByNetshop());
				auto hash = info.m_NameHash;
				auto value = stat.m_Value;
				auto write_stat = [hash, value] {
					if (auto data = Pointers.StatsMgr->GetStat(hash))
					{
						StatValue stat_value{};
						stat_value.m_AsInt = value;
						WriteStat(hash, stat_value, data);
					}
				};
				if (ImGui::SmallButton(std::format("Write##{}", stat.m_Label).c_str()))
				{
					FiberPool::Push(write_stat);
				}
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					FiberPool::Push(write_stat);
				if (info.m_Data->IsControlledByNetshop() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("This stat is controlled by the netshop. Right-click to force the write anyway");
				ImGui::EndDisabled();
			}
		}));

		character->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			struct CharacterSkill
			{
				const char* m_Label;
				const char* m_Stat;
				float m_Value;
			};

			static CharacterSkill skills[] = {
				{"Stamina", "MPX_SCRIPT_INCREASE_STAM", 0.f},
				{"Strength", "MPX_SCRIPT_INCREASE_STRENGTH", 0.f},
				{"Lung Capacity", "MPX_SCRIPT_INCREASE_LUNG", 0.f},
				{"Flying", "MPX_SCRIPT_INCREASE_FLYING", 0.f},
				{"Shooting", "MPX_SCRIPT_INCREASE_SHOOTING", 0.f},
				{"Driving", "MPX_SCRIPT_INCREASE_DRIVING", 0.f},
				{"Stealth", "MPX_SCRIPT_INCREASE_STEALTH", 0.f},
			};

			for (auto& skill : skills)
			{
				auto info = GetStatInfo(skill.m_Stat);
				if (!info.IsValid())
					continue;

				ImGui::SetNextItemWidth(220.f);
				ImGui::SliderFloat(skill.m_Label, &skill.m_Value, 0.f, 100.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
				ImGui::SameLine();
				if (ImGui::SmallButton(std::format("Write##{}", skill.m_Label).c_str()))
				{
					auto hash = info.m_NameHash;
					auto value = skill.m_Value;
					FiberPool::Push([hash, value] {
						StatValue stat_value{};
						stat_value.m_AsFloat[0] = value;
						auto data = Pointers.StatsMgr->GetStat(hash);
						if (data)
							WriteStat(hash, stat_value, data);
					});
				}
			}

			if (ImGui::Button("Refresh All"))
			{
				for (auto& skill : skills)
				{
					auto info = GetStatInfo(skill.m_Stat);
					if (info.IsValid() && info.m_Data->GetType() == sStatData::Type::FLOAT)
						skill.m_Value = info.m_Data->GetFloat();
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Max All"))
			{
				for (auto& skill : skills)
					skill.m_Value = 100.f;

				FiberPool::Push([] {
					for (const auto& skill : skills)
					{
						auto info = GetStatInfo(skill.m_Stat);
						if (info.IsValid())
						{
							StatValue stat_value{};
							stat_value.m_AsFloat[0] = 100.f;
							WriteStat(info.m_NameHash, stat_value, info.m_Data);
						}
					}
				});
			}
			ImGui::SameLine();
			if (ImGui::Button("Reset All"))
			{
				for (auto& skill : skills)
					skill.m_Value = 0.f;

				FiberPool::Push([] {
					for (const auto& skill : skills)
					{
						auto info = GetStatInfo(skill.m_Stat);
						if (info.IsValid())
						{
							StatValue stat_value{};
							stat_value.m_AsFloat[0] = 0.f;
							WriteStat(info.m_NameHash, stat_value, info.m_Data);
						}
					}
				});
			}
		}));

		packed->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			// TODO: improve packed stat editor
			static PackedStatInfo current_info{0, false, true};
			static StatValue value{};

			ImGui::SetNextItemWidth(200.f);
			if (ImGui::InputInt("Index", &current_info.m_Index))
			{
				current_info = GetPackedStatInfo(current_info.m_Index);
				if (current_info.IsValid())
					ReadPackedStat(value, current_info);
			}

			if (!current_info.IsValid())
				return ImGui::TextDisabled("Index not valid");

			RenderPackedStatEditor(value, current_info);

			if (ImGui::Button("Refresh##packed"))
				ReadPackedStat(value, current_info);
			ImGui::SameLine();
			if (ImGui::Button("Write##packed"))
				FiberPool::Push([] {
					WritePackedStat(value, current_info);
				});
		}));

		packed_range->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			static int start{}, end{}, value{};

			ImGui::SetNextItemWidth(150.f);
			ImGui::InputInt("Start", &start);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(150.f);
			ImGui::InputInt("End", &end);
			ImGui::SetNextItemWidth(150.f);
			ImGui::InputScalar("Value##packed_range", ImGuiDataType_U8, &value);
			ImGui::SameLine();
			if (ImGui::Button("Write##packed_range"))
				FiberPool::Push([] {
					WritePackedStatRange(start, end, value);
				});
		}));

		from_clipboard->AddItem(std::make_unique<ImGuiItem>([] {
			if (!NativeInvoker::AreHandlersCached())
				return ImGui::TextDisabled("Natives not cached yet");

			if (ImGui::Button("Load from Clipboard"))
			{
				auto clip_text = std::string(ImGui::GetClipboardText());
				FiberPool::Push([clip_text] {
					for (auto line : clip_text | std::ranges::views::split('\n'))
					{
						auto components = TrimString(std::string_view{line.begin(), line.end()}) | std::ranges::views::split('=') | std::ranges::to<std::vector<std::string>>();

						if (components.size() != 2)
						{
							LOGF(WARNING, "Load From Clipboard: line \"{}\" is malformed", std::string_view{line.begin(), line.end()});
							continue;
						}

						auto info = GetStatInfo(TrimString(components[0]));
						if (!info.IsValid())
						{
							LOGF(WARNING, "Load From Clipboard: cannot find stat {}", components[0]);
							continue;
						}

						WriteStatWithStringValue(info.m_NameHash, TrimString(components[1]), info.m_Data);
					}
				});
			}
		}));

		menu->AddItem(std::move(normal));
		menu->AddItem(std::move(all_stats));
		menu->AddItem(std::move(money_rp));
		menu->AddItem(std::move(character));
		menu->AddItem(std::move(packed));
		menu->AddItem(std::move(packed_range));
		menu->AddItem(std::move(from_clipboard));
		return menu;
	}
}