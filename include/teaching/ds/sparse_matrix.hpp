#pragma once

// ADT (D,R,P)：D 为带坐标的已录入元素，R 为行列有序三元组，P 为压缩存储、稀疏因子和转置。
// 追加有序三元组摊销 O(1)，快速转置 O(列数+三元组数)，辅助空间 O(列数)（另存结果）。
#include "seq_list.hpp"

#include <tuple>

namespace teaching::ds {

template<class T>
struct Triple { std::size_t row = 0, col = 0; T value{}; };

template<class T> struct SparseTranspose;

template<class T>
class SparseMatrix {
public:
    SparseMatrix(std::size_t rows = 0, std::size_t columns = 0) : rows_(rows), columns_(columns) {}
    std::size_t rows() const noexcept { return rows_; }
    std::size_t columns() const noexcept { return columns_; }
    const SeqList<Triple<T>>& triples() const noexcept { return values_; }
    double density() const noexcept {
        return rows_ && columns_ ? static_cast<double>(values_.size()) / static_cast<double>(rows_) / static_cast<double>(columns_) : 0;
    }
    void append(Triple<T> triple) {
        if (triple.row >= rows_ || triple.col >= columns_) throw std::out_of_range("sparse matrix coordinates");
        if (!values_.empty()) {
            const auto& last = values_.back();
            if (std::tie(triple.row, triple.col) <= std::tie(last.row, last.col)) {
                throw std::invalid_argument("sparse triples must be in strictly increasing row order");
            }
        }
        values_.push_back(std::move(triple));
    }
    SparseTranspose<T> fastTranspose() const;
private:
    std::size_t rows_, columns_;
    SeqList<Triple<T>> values_;
};

template<class T>
struct SparseTranspose {
    SparseMatrix<T> matrix;
    SeqList<std::size_t> num, cpot;
    std::size_t steps = 0;
};

template<class T>
SparseTranspose<T> SparseMatrix<T>::fastTranspose() const {
    SparseTranspose<T> result{SparseMatrix(columns_, rows_), SeqList<std::size_t>(columns_), SeqList<std::size_t>(columns_), 0};
    for (const auto& triple : values_) {
        ++result.num[triple.col];
        ++result.steps;
    }
    for (std::size_t col = 1; col < columns_; ++col) {
        result.cpot[col] = result.cpot[col - 1] + result.num[col - 1];
        ++result.steps;
    }
    auto next = result.cpot;
    result.matrix.values_.resize(values_.size());
    for (const auto& triple : values_) {
        result.matrix.values_[next[triple.col]++] = {triple.col, triple.row, triple.value};
        ++result.steps;
    }
    return result;
}

}  // namespace teaching::ds
