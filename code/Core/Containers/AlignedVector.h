/*
 * TRAKTOR
 * Copyright (c) 2022-2027 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include "Core/Config.h"
#include "Core/Containers/VectorConstructor.h"
#include "Core/Memory/IAllocator.h"
#include "Core/Memory/MemoryConfig.h"
#include "Core/Misc/Align.h"

namespace traktor
{

/*! Vector container which strict item alignment.
 * \ingroup Core
 *
 * This container is designed to be a drop-in replacement
 * for STL vector.
 */
template < typename ItemType, typename Constructor = VectorConstructor< ItemType > >
class AlignedVector
{
	enum
	{
		MaxCapacityAlignment = 256 * 1024,
		MinCapacity = 32,
		Alignment = 16
	};

public:
	typedef ItemType value_type;
	typedef size_t size_type;
	typedef int difference_type;
	typedef const value_type* const_pointer;
	typedef const value_type& const_reference;
	typedef value_type* pointer;
	typedef value_type& reference;

	class const_iterator
	{
	public:
		typedef std::random_access_iterator_tag iterator_category;
		typedef ItemType value_type;
		typedef int difference_type;
		typedef const value_type* pointer;
		typedef const value_type& reference;
		typedef const value_type* const_pointer;
		typedef const value_type& const_reference;

		const_iterator() = default;

		const_iterator(const const_iterator& r)
		:	m_ptr(r.m_ptr)
		{
		}

		reference operator * () const
		{
			return *m_ptr;
		}

		pointer operator -> () const
		{
			return m_ptr;
		}

		reference operator [] (int32_t offset) const
		{
			return *(m_ptr + offset);
		}

		const_iterator operator + (int32_t offset) const
		{
			return const_iterator(m_ptr + offset);
		}

		const_iterator operator + (uint32_t offset) const
		{
			return const_iterator(m_ptr + offset);
		}

#if !defined(__RPI__) || defined(__aarch64__)
		const_iterator operator + (size_t offset) const
		{
			return const_iterator(m_ptr + offset);
		}
#endif

		const_iterator operator - (int32_t offset) const
		{
			return const_iterator(m_ptr - offset);
		}

		const_iterator operator - (uint32_t offset) const
		{
			return const_iterator(m_ptr - offset);
		}

#if !defined(__RPI__) || defined(__aarch64__)
		const_iterator operator - (size_t offset) const
		{
			return const_iterator(m_ptr - offset);
		}
#endif

		void operator += (int32_t offset)
		{
			m_ptr += offset;
		}

		void operator -= (int32_t offset)
		{
			m_ptr -= offset;
		}

		const_iterator operator ++ ()		// pre-fix
		{
			return const_iterator(++m_ptr);
		}

		const_iterator operator ++ (int)	// post-fix
		{
			return const_iterator(m_ptr++);
		}

		const_iterator operator -- ()
		{
			return const_iterator(--m_ptr);
		}

		const_iterator operator -- (int)
		{
			return const_iterator(m_ptr--);
		}

		bool operator == (const const_iterator& r) const
		{
			return m_ptr == r.m_ptr;
		}

		bool operator != (const const_iterator& r) const
		{
			return m_ptr != r.m_ptr;
		}

		bool operator < (const const_iterator& r) const
		{
			return m_ptr < r.m_ptr;
		}

		bool operator > (const const_iterator& r) const
		{
			return m_ptr > r.m_ptr;
		}

		bool operator >= (const const_iterator& r) const
		{
			return m_ptr >= r.m_ptr;
		}

		difference_type operator - (const const_iterator& r) const
		{
			return difference_type(m_ptr - r.m_ptr);
		}

		const_iterator& operator = (const const_iterator& r)
		{
			m_ptr = r.m_ptr;
			return *this;
		}

		const_pointer _const_ptr() const
		{
			return m_ptr;
		}

	protected:
		friend class AlignedVector;
		ItemType* m_ptr = nullptr;

		explicit const_iterator(ItemType* ptr)
		:	m_ptr(ptr)
		{
		}
	};

	class iterator : public const_iterator
	{
	public:
		typedef const_iterator _O;
		typedef std::random_access_iterator_tag iterator_category;
		typedef ItemType value_type;
		typedef int difference_type;
		typedef value_type* pointer;
		typedef value_type& reference;

		iterator() = default;

		reference operator * () const
		{
			return *_O::m_ptr;
		}

		pointer operator -> () const
		{
			return _O::m_ptr;
		}

		reference operator [] (int32_t offset) const
		{
			return *(_O::m_ptr + offset);
		}

		iterator operator + (int32_t offset) const
		{
			return iterator(_O::m_ptr + offset);
		}

		iterator operator + (uint32_t offset) const
		{
			return iterator(_O::m_ptr + offset);
		}		

#if !defined(__RPI__) || defined(__aarch64__)
		iterator operator + (size_t offset) const
		{
			return iterator(_O::m_ptr + offset);
		}
#endif

		iterator operator - (int32_t offset) const
		{
			return iterator(_O::m_ptr - offset);
		}

		iterator operator - (uint32_t offset) const
		{
			return iterator(_O::m_ptr - offset);
		}

#if !defined(__RPI__) || defined(__aarch64__)
		iterator operator - (size_t offset) const
		{
			return iterator(_O::m_ptr - offset);
		}
#endif

		iterator operator ++ ()		// pre-fix
		{
			return iterator(++_O::m_ptr);
		}

		iterator operator ++ (int)	// post-fix
		{
			return iterator(_O::m_ptr++);
		}

		iterator operator -- ()
		{
			return iterator(--_O::m_ptr);
		}

		iterator operator -- (int)
		{
			return iterator(_O::m_ptr--);
		}

		bool operator == (const iterator& r) const
		{
			return _O::m_ptr == r.m_ptr;
		}

		bool operator != (const iterator& r) const
		{
			return _O::m_ptr != r.m_ptr;
		}

		bool operator < (const iterator& r) const
		{
			return _O::m_ptr < r.m_ptr;
		}

		bool operator > (const iterator& r) const
		{
			return _O::m_ptr > r.m_ptr;
		}

		bool operator >= (const iterator& r) const
		{
			return _O::m_ptr >= r.m_ptr;
		}

		difference_type operator - (const const_iterator& r) const
		{
			return difference_type(_O::m_ptr - r._const_ptr());
		}

	protected:
		friend class AlignedVector;

		explicit iterator(ItemType* ptr)
		:	const_iterator(ptr)
		{
		}
	};

	class const_reverse_iterator
	{
	public:
		typedef std::random_access_iterator_tag iterator_category;
		typedef ItemType value_type;
		typedef int difference_type;
		typedef const value_type* pointer;
		typedef const value_type& reference;
		typedef const value_type* const_pointer;
		typedef const value_type& const_reference;

		const_reverse_iterator() = default;

		const_reverse_iterator(const const_reverse_iterator& r)
		:	m_ptr(r.m_ptr)
		{
		}

		reference operator * () const
		{
			return *m_ptr;
		}

		pointer operator -> () const
		{
			return m_ptr;
		}

		const_reverse_iterator operator + (int32_t offset) const
		{
			return const_reverse_iterator(m_ptr - offset);
		}

		const_reverse_iterator operator + (size_t offset) const
		{
			return const_reverse_iterator(m_ptr - offset);
		}

		const_reverse_iterator operator - (int32_t offset) const
		{
			return const_reverse_iterator(m_ptr + offset);
		}

		const_reverse_iterator operator - (size_t offset) const
		{
			return const_reverse_iterator(m_ptr + offset);
		}

		void operator += (int offset)
		{
			m_ptr -= offset;
		}

		void operator -= (int offset)
		{
			m_ptr += offset;
		}

		const_reverse_iterator operator ++ ()		// pre-fix
		{
			return const_reverse_iterator(--m_ptr);
		}

		const_reverse_iterator operator ++ (int)	// post-fix
		{
			return const_reverse_iterator(m_ptr--);
		}

		const_reverse_iterator operator -- ()
		{
			return const_reverse_iterator(++m_ptr);
		}

		const_reverse_iterator operator -- (int)
		{
			return const_reverse_iterator(m_ptr++);
		}

		bool operator == (const const_reverse_iterator& r) const
		{
			return m_ptr == r.m_ptr;
		}

		bool operator != (const const_reverse_iterator& r) const
		{
			return m_ptr != r.m_ptr;
		}

		difference_type operator - (const const_reverse_iterator& r) const
		{
			return difference_type(m_ptr - r.m_ptr);
		}

		const_reverse_iterator& operator = (const const_reverse_iterator& r)
		{
			m_ptr = r.m_ptr;
			return *this;
		}

		const_pointer _const_ptr() const
		{
			return m_ptr;
		}

	protected:
		friend class AlignedVector;
		ItemType* m_ptr = nullptr;

		explicit const_reverse_iterator(ItemType* ptr)
		:	m_ptr(ptr)
		{
		}
	};

	class reverse_iterator : public const_reverse_iterator
	{
	public:
		typedef const_reverse_iterator _O;
		typedef std::random_access_iterator_tag iterator_category;
		typedef ItemType value_type;
		typedef int difference_type;
		typedef value_type* pointer;
		typedef value_type& reference;

		reference operator * ()
		{
			return *_O::m_ptr;
		}

		pointer operator -> ()
		{
			return _O::m_ptr;
		}

		reverse_iterator operator + (int32_t offset) const
		{
			return reverse_iterator(_O::m_ptr - offset);
		}

		reverse_iterator operator + (size_t offset) const
		{
			return reverse_iterator(_O::m_ptr - offset);
		}

		reverse_iterator operator - (int32_t offset) const
		{
			return reverse_iterator(_O::m_ptr + offset);
		}

		reverse_iterator operator - (size_t offset) const
		{
			return reverse_iterator(_O::m_ptr + offset);
		}

		reverse_iterator operator ++ ()		// pre-fix
		{
			return reverse_iterator(--_O::m_ptr);
		}

		reverse_iterator operator ++ (int)	// post-fix
		{
			return reverse_iterator(_O::m_ptr--);
		}

		reverse_iterator operator -- ()
		{
			return reverse_iterator(++_O::m_ptr);
		}

		reverse_iterator operator -- (int)
		{
			return reverse_iterator(_O::m_ptr++);
		}

		bool operator == (const reverse_iterator& r) const
		{
			return _O::m_ptr == r.m_ptr;
		}

		bool operator != (const reverse_iterator& r) const
		{
			return _O::m_ptr != r.m_ptr;
		}

		difference_type operator - (const const_reverse_iterator& r) const
		{
			return difference_type(_O::m_ptr - r._const_ptr());
		}

	protected:
		friend class AlignedVector;

		explicit reverse_iterator(ItemType* ptr)
		:	const_reverse_iterator(ptr)
		{
		}
	};

	AlignedVector()
	:	m_data(nullptr)
	,	m_size(0)
	,	m_capacity(0)
	{
	}

	AlignedVector(const AlignedVector< ItemType >& src)
	:	m_data(nullptr)
	,	m_size(0)
	,	m_capacity(0)
	{
		insert(begin(), src.begin(), src.end());
	}

	AlignedVector(AlignedVector< ItemType >&& src) noexcept
	:	m_data(src.m_data)
	,	m_size(src.m_size)
	,	m_capacity(src.m_capacity)
	{
		src.m_data = nullptr;
		src.m_size = 0;
		src.m_capacity = 0;
	}

	AlignedVector(const std::initializer_list< ItemType >& iv) noexcept
	:	m_data(nullptr)
	,	m_size(0)
	,	m_capacity(0)
	{
		reserve(iv.size());
		for (auto it = std::begin(iv); it != std::end(iv); ++it)
			push_back(*it);
	}

	explicit AlignedVector(size_t size, const ItemType& value = ItemType())
	:	m_data(nullptr)
	,	m_size(0)
	,	m_capacity(0)
	{
		resize(size, value);
	}

	template < typename IteratorType >
	explicit AlignedVector(const IteratorType& from, const IteratorType& to)
	:	m_data(nullptr)
	,	m_size(0)
	,	m_capacity(0)
	{
		const size_t nsize = std::distance(from, to);
		reserve(nsize);
		for (IteratorType i = from; i != to; ++i)
			push_back(*i);
	}

	virtual ~AlignedVector()
	{
		clear();
	}

	/*! Get number of elements in vector.
	 *
	 * \return Number of elements.
	 */
	size_t size() const
	{
		return m_size;
	}

	/*! Get number of elements allocated by vector.
	 *
	 * \return Number of allocated elements.
	 */
	size_t capacity() const
	{
		return m_capacity;
	}

	/*! Check if vector is empty.
	 *
	 * \return True if vector empty.
	 */
	bool empty() const
	{
		return m_size == 0;
	}

	/*! Clear vector.
	 *
	 * Clear frees all memory allocated
	 * by the vector.
	 */
	void clear()
	{
		for (size_t i = 0; i < m_size; ++i)
			Constructor::destroy(m_data[i]);

		getAllocator()->free(m_data);

		m_data = nullptr;
		m_size = 0;
		m_capacity = 0;
	}

	/*! Resize vector.
	 *
	 * Allocates more elements if required.
	 * If vector shrink then no reallocation is performed.
	 *
	 * \param size New size of vector.
	 */
	void resize(size_t size)
	{
        ItemType T_ALIGN16 zero = {};
		resize(size, zero);
	}

	/*! Resize vector, pad with given value.
	 *
	 * Allocates more elements if required.
	 * If vector shrink then no reallocation is performed.
	 *
	 * \param size New size of vector.
	 * \param pad Pad value.
	 */
	void resize(size_t size, const ItemType& pad)
	{
		if (size > m_size)
		{
			if (size > m_capacity)
			{
				reserve(size);
				T_ASSERT(size <= m_capacity);
			}
			for (size_t i = m_size; i < size; ++i)
				Constructor::construct(m_data[i], pad);
		}
		else
		{
			for (size_t i = size; i < m_size; ++i)
				Constructor::destroy(m_data[i]);
		}

		m_size = size;
	}

	/*! Ensure vector capacity.
	 *
	 * \param capacity Vector capacity.
	 */
	void reserve(size_t capacity)
	{
		if (capacity > m_capacity)
		{
			size_t capacityAlignment = (m_capacity > MinCapacity ? m_capacity : MinCapacity);
			if (capacityAlignment > MaxCapacityAlignment)
				capacityAlignment = MaxCapacityAlignment;

			const size_t newCapacity = alignUp(capacity, capacityAlignment);
			ItemType* data = reinterpret_cast< ItemType* >(getAllocator()->alloc(newCapacity * sizeof(ItemType), Alignment, T_FILE_LINE));
			if (m_data)
			{
				for (size_t i = 0; i < m_size; ++i)
				{
					Constructor::move(data[i], m_data[i]);
					Constructor::destroy(m_data[i]);
				}
				getAllocator()->free(m_data);
			}

			m_data = data;
			m_capacity = newCapacity;
		}
	}

	/*! Push default value onto vector.
	 *
	 * \param item Item value.
	 */
	ItemType& push_back()
	{
		grow(1);
		Constructor::construct(m_data[m_size - 1]);
		return m_data[m_size - 1];
	}

	/*! Push value onto vector.
	 *
	 * \param item Item value.
	 */
	void push_back(const ItemType& item)
	{
		grow(1);
		Constructor::construct(m_data[m_size - 1], item);
	}

	/*! Pop value from vector. */
	void pop_back()
	{
		T_ASSERT(m_size > 0);
		Constructor::destroy(m_data[m_size - 1]);
		shrink(1);
	}

	/*! Swap vector content. */
	void swap(AlignedVector< ItemType >& rh)
	{
		{ auto tmp = m_data; m_data = rh.m_data; rh.m_data = tmp; }
		{ auto tmp = m_size; m_size = rh.m_size; rh.m_size = tmp; }
		{ auto tmp = m_capacity; m_capacity = rh.m_capacity; rh.m_capacity = tmp; }
	}

	/*! Get pointer to first element in vector.
	 *
	 * \return Pointer to first element.
	 */
	ItemType* ptr()
	{
		return m_data;
	}

	/*! Get constant pointer to first element in vector.
	 *
	 * \return Pointer to first element.
	 */
	const ItemType* c_ptr() const
	{
		return m_data;
	}

	/*! Return reference to value first in vector.
	 *
	 * \return Value reference.
	 */
	ItemType& front()
	{
		T_ASSERT(m_size > 0);
		return *m_data;
	}

	/*! Return reference to value first in vector.
	 *
	 * \return Value reference.
	 */
	const ItemType& front() const
	{
		T_ASSERT(m_size > 0);
		return *m_data;
	}

	/*! Return reference to value last in vector.
	 *
	 * \return Value reference.
	 */
	ItemType& back()
	{
		T_ASSERT(m_size > 0);
		return m_data[m_size - 1];
	}

	/*! Return reference to value last in vector.
	 *
	 * \return Value reference.
	 */
	const ItemType& back() const
	{
		T_ASSERT(m_size > 0);
		return m_data[m_size - 1];
	}

	/*! Return iterator at first element.
	 *
	 * \return Iterator.
	 */
	iterator begin()
	{
		return iterator(m_data);
	}

	/*! Return reverse iterator.
	 *
	 * \return Iterator.
	 */
	reverse_iterator rbegin()
	{
		return reverse_iterator(&m_data[m_size - 1]);
	}

	/*! Return iterator one step beyond last element.
	 *
	 * \return Iterator.
	 */
	iterator end()
	{
		return iterator(&m_data[m_size]);
	}

	/*! Return reverse iterator at first element.
	 *
	 * \return Iterator.
	 */
	reverse_iterator rend()
	{
		return reverse_iterator(&m_data[-1]);
	}

	/*! Return constant iterator at first element.
	 *
	 * \return Iterator.
	 */
	const_iterator begin() const
	{
		return const_iterator(m_data);
	}

	/*! Return constant reverse iterator.
	 *
	 * \return Iterator.
	 */
	const_reverse_iterator rbegin() const
	{
		return const_reverse_iterator(&m_data[m_size - 1]);
	}

	/*! Return constant iterator one step beyond last element.
	 *
	 * \return Iterator.
	 */
	const_iterator end() const
	{
		return const_iterator(&m_data[m_size]);
	}

	/*! Return constant reverse iterator at first element.
	 *
	 * \return Iterator.
	 */
	const_reverse_iterator rend() const
	{
		return const_reverse_iterator(&m_data[-1]);
	}

	/*! Erase element.
	 *
	 * \param where Iterator at element.
	 * \return New iterator at next element.
	 */
	iterator erase(const iterator& where)
	{
		T_ASSERT(m_size > 0);
		const size_t offset = size_t(where.m_ptr - m_data);

		for (size_t i = offset; i < m_size - 1; ++i)
		{
			Constructor::destroy(m_data[i]);
			move(i, i + 1);
		}

		Constructor::destroy(m_data[m_size - 1]);
		shrink(1);

		return iterator(&m_data[offset]);
	}

	/*! Erase range of elements.
	 *
	 * \param where Iterator at element.
	 * \param last Iterator to last element.
	 * \return New iterator at next element.
	 */
	iterator erase(const iterator& where, const iterator& last)
	{
		T_ASSERT(where.m_ptr <= last.m_ptr);

		const size_t offset = size_t(where.m_ptr - m_data);
		const size_t count = size_t(last.m_ptr - where.m_ptr);
		T_ASSERT(count <= m_size);

		if (count > 0)
		{
			// Shift later elements down; destination is alive (either an erased
			// slot or a previously moved-from slot), so destroy before placement-new.
			for (size_t i = offset; i < m_size - count; ++i)
			{
				Constructor::destroy(m_data[i]);
				move(i, i + count);
			}

			// Destroy any erased-but-not-shifted-over elements plus the moved-from tail.
			for (size_t i = m_size - count; i < m_size; ++i)
				Constructor::destroy(m_data[i]);

			shrink(count);
		}

		return iterator(&m_data[offset]);
	}

	/*! Insert element into vector.
	 *
	 * \param where Iterator at element.
	 * \param item Item value.
	 * \return Iterator at new element.
	 */
	iterator insert(const iterator& where, const ItemType& item)
	{
		const size_t size = m_size;
		const size_t offset = size_t(where.m_ptr - m_data);

		grow(1);

		if (offset < size)
		{
			// Move last existing element into newly-grown raw slot.
			Constructor::move(m_data[size], m_data[size - 1]);

			// Shift interior right by one; destination is moved-from-but-alive, destroy first.
			for (size_t i = size - 1; i > offset; --i)
			{
				Constructor::destroy(m_data[i]);
				Constructor::move(m_data[i], m_data[i - 1]);
			}

			// m_data[offset] is moved-from; destroy before placement-new.
			Constructor::destroy(m_data[offset]);
		}

		Constructor::construct(m_data[offset], item);

		return iterator(&m_data[offset]);
	}

	/*! Insert elements into vector.
	 *
	 * \param where Iterator at element.
	 * \param from Iterator at first insert element.
	 * \param to Iterator at last insert element.
	 * \return Iterator at new element.
	 */
	template< typename IteratorType >
	iterator insert(const iterator& where, const IteratorType& from, const IteratorType& to)
	{
		const size_t size = m_size;
		const size_t offset = size_t(where.m_ptr - m_data);
		const size_t count = std::distance(from, to);

		if (count == 0)
			return iterator(&m_data[offset]);

		grow(count);

		// Shift elements [offset, size) right by `count`.
		// Destinations >= size are raw (newly grown); destinations < size are alive — destroy first.
		for (size_t k = 0; k < size - offset; ++k)
		{
			const size_t p = size - 1 - k;
			const size_t d = p + count;
			if (d >= size)
				Constructor::move(m_data[d], m_data[p]);
			else
			{
				Constructor::destroy(m_data[d]);
				Constructor::move(m_data[d], m_data[p]);
			}
		}

		// Source slots in [offset, min(offset+count, size)) are alive (moved-from); destroy
		// them before placement-new. Slots in [size, offset+count) are still raw.
		const size_t destroyEnd = std::min< size_t >(offset + count, size);
		for (size_t i = offset; i < destroyEnd; ++i)
			Constructor::destroy(m_data[i]);

		IteratorType mutfrom = from;
		for (size_t i = 0; i < count; ++i)
		{
			Constructor::construct(m_data[i + offset], *mutfrom);
			mutfrom++;
		}

		return iterator(&m_data[offset]);
	}

	/*! Insert elements into vector.
	 *
	 * \param where Iterator at element.
	 * \param from Iterator at first insert element.
	 * \param to Iterator at last insert element.
	 * \return Iterator at new element.
	 */
	iterator insert(const iterator& where, const ItemType* from, const ItemType* to)
	{
		const size_t size = m_size;
		const size_t offset = size_t(where.m_ptr - m_data);
		const size_t count = size_t(to - from);

		if (count == 0)
			return iterator(&m_data[offset]);

		grow(count);

		for (size_t k = 0; k < size - offset; ++k)
		{
			const size_t p = size - 1 - k;
			const size_t d = p + count;
			if (d >= size)
				Constructor::move(m_data[d], m_data[p]);
			else
			{
				Constructor::destroy(m_data[d]);
				Constructor::move(m_data[d], m_data[p]);
			}
		}

		const size_t destroyEnd = std::min< size_t >(offset + count, size);
		for (size_t i = offset; i < destroyEnd; ++i)
			Constructor::destroy(m_data[i]);

		for (size_t i = 0; i < count; ++i)
			Constructor::construct(m_data[i + offset], from[i]);

		return iterator(&m_data[offset]);
	}

	ItemType& operator [] (size_t index)
	{
		T_ASSERT(index < m_size);
		return m_data[index];
	}

	const ItemType& operator [] (size_t index) const
	{
		T_ASSERT(index < m_size);
		return m_data[index];
	}

	AlignedVector< ItemType >& operator = (const AlignedVector< ItemType >& src)
	{
		resize(0);
		insert(begin(), src.begin(), src.end());
		return *this;
	}

	AlignedVector< ItemType >& operator = (AlignedVector< ItemType >&& src) noexcept
	{
		clear();

		m_data = src.m_data;
		m_size = src.m_size;
		m_capacity = src.m_capacity;

		src.m_data = nullptr;
		src.m_size = 0;
		src.m_capacity = 0;

		return *this;
	}

	bool operator == (const AlignedVector< ItemType >& rh) const
	{
		if (m_size != rh.size())
			return false;

		for (size_t i = 0; i < m_size; ++i)
		{
			if ((*this)[i] != rh[i])
				return false;
		}

		return true;
	}

	bool operator != (const AlignedVector< ItemType >& rh) const
	{
		return !(*this == rh);
	}

private:
	ItemType* m_data;
	size_t m_size;
	size_t m_capacity;

	void move(size_t target, size_t source)
	{
		Constructor::move(m_data[target], m_data[source]);
	}

	void grow(size_t count)
	{
		const size_t newSize = m_size + count;
		if (newSize > m_capacity)
			reserve(newSize);
		m_size = newSize;
		T_ASSERT(m_size <= m_capacity);
	}

	void shrink(size_t count)
	{
		m_size -= count;
	}
};

}
